// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual windows (window.h, SL_WINDOW_VIRTUAL) presenting the GPU sink's main target, headless: no platform window
// opens. A 16 x 16 target letterboxed into windows of other shapes, windows made before and after the sink, the 2D
// layer (SL_TARGET_LAYER) drawn over it at the window's resolution and placed by its anchors, the post chain's upscales
// and sharpening (sl_render_set_post), the overlay drawn over the letterboxed frame, each frame presented as it was
// rendered with interpolation off, a game thread's frames that copy running their copies while the window presents a
// third of them, the main target following the window bound to the settings: its aspect, its render scale, the post
// chain, supersampling, specialized shaders and smoothed text, and a draw scale below the render scale shown where the
// whole target is, through the blit and the post chain, with dynamic resolution following the bound window's setting,
// and a window not bound timed once a present, and a followed window's target at its box: presented pixel for pixel,
// supersampled, copied, at a draw scale below its ceiling, resized, and held at the whole scale for the goldens
// library; and a present's main pass drawn straight into the bound window's image and its first clear as the pass's
// load op, against the pass drawn through the main target, byte for byte. Needs a GPU, and for dynamic
// resolution one whose fence queries take no lock its submits take (gpu::Caps::query_beside_submit), as each of SDL
// 3.4's backends does.
//
// SDL's GPU device needs a video driver with Vulkan, so not "dummy": SONAR_GPU_TEST_VIDEO_DRIVER names one, such
// as "offscreen" on lavapipe, else the platform's default runs. Either way no window appears: virtual windows have
// none.
#include <sonar/dev/goldens.h>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>
#include <sonar/window.h>
#include <sonar/dev/window.h>
#if SONAR_TEST_UI
#include <sonar/ui.h>

#include "ui/ui.hpp"
#endif

#include <sonar/base/math.hpp>
#include <sonar/time.h>

#include "render/gpu_sink.hpp"
#include "render/render.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>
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

    // At a logical size of its own, with no aspect and no scale, and at a count of samples.
    static void start_render_at(uint32_t width, uint32_t height, uint32_t samples = 0) {
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = width;
        desc.height = height;
        desc.pipeline_cache = "";
        desc.samples = samples;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
};

sl_window virtual_window(uint32_t width, uint32_t height) {
    sl_window_desc desc{};
    desc.flags = SL_WINDOW_VIRTUAL;
    desc.width = width;
    desc.height = height;
    desc.pacing = SL_WINDOW_PACING_IMMEDIATE;
    const sl_window window = sl_window_create(&desc);
    REQUIRE(window.id != 0);
    return window;
}

// A window's latest present.
class Pixels {
  public:
    Pixels(sl_window window, uint32_t width, uint32_t height) : width_(width), data_(size_t{width} * height * 4) {
        REQUIRE_EQ(sl_window_read_pixels(window, data_.data(), data_.size(), 0), SL_OK);
    }
    Rgba at(uint32_t x, uint32_t y) const {
        const uint8_t* p = data_.data() + (size_t{y} * width_ + x) * 4;
        return {p[0], p[1], p[2], p[3]};
    }
    bool operator==(const Pixels& other) const { return data_ == other.data_; }
    const std::vector<uint8_t>& bytes() const { return data_; }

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
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
}

// A rectangle in clip space, wound counter-clockwise, at depth z.
sl_mesh quad(float x0, float y0, float x1, float y1, float z = 0.5f) {
    static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    const float v[] = {x0, y0, z, x1, y0, z, x1, y1, z, x0, y0, z, x1, y1, z, x0, y1, z};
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

// Everything below a line rising half the height across the width, from a quarter up at the left: in 16 x 16 pixels,
// a staircase of 4 steps 4 pixels long.
sl_mesh slope() {
    static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    const float v[] = {-1.0f, -1.0f, 0.5f, 1.0f, -1.0f, 0.5f, 1.0f,  0.0f,  0.5f,
                       -1.0f, -1.0f, 0.5f, 1.0f, 0.0f,  0.5f, -1.0f, -0.5f, 0.5f};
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
    REQUIRE_EQ(sl_frame_draw(frame, v, &desc), SL_OK);
}

void present(sl_window window) {
    CHECK(sl_window_frame_begin(window) != 0);
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
}

// sl_render_stats' counts of what the GPU sink encoded for the frames' draws: draws, draw calls, then pipeline,
// buffer, texture and storage buffer bindings, and uniform pushes.
using DrawCounts = std::array<uint64_t, 7>;
DrawCounts draw_counts() {
    sl_render_stats s;
    sl_render_get_stats(&s);
    return {s.draws,         s.draw_calls,    s.pipeline_binds, s.buffer_binds,
            s.texture_binds, s.storage_binds, s.uniform_pushes};
}
// What they gained since `before`.
DrawCounts added_since(const DrawCounts& before) {
    DrawCounts now = draw_counts();
    for (size_t i = 0; i < now.size(); ++i)
        now[i] -= before[i];
    return now;
}

// The main target's logical columns 0 to 5 light and the rest dark, white and black unless given: one vertical edge,
// off its middle. Or the mesh given, light on dark.
class Edge {
  public:
    explicit Edge(float light = 1.0f, float dark = 0.0f) : Edge(quad(-1.0f, -1.0f, -0.25f, 1.0f), light, dark) {}
    Edge(sl_mesh mesh, float light, float dark) : mesh_(mesh), material_(opaque()), light_(light), dark_(dark) {}

    // Renders it into the target and presents it in the window, twice: the first submit makes the pipeline.
    void show(sl_window window) const {
        for (int i = 0; i < 2; ++i) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc main = view({dark_, dark_, dark_, 1.0f});
            const sl_view v = sl_frame_view(frame, &main);
            draw(frame, v, mesh_, material_, {light_, light_, light_, 1.0f});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            present(window);
        }
    }

  private:
    sl_mesh mesh_;
    sl_material material_;
    float light_, dark_;
};

void set_post(sl_upscale upscale, sl_sharpen sharpen = SL_SHARPEN_NONE, sl_antialias antialias = SL_ANTIALIAS_NONE) {
    sl_post_desc post{};
    post.antialias = antialias;
    post.upscale = upscale;
    post.sharpen = sharpen;
    REQUIRE_EQ(sl_render_set_post(&post), SL_OK);
}

// The main target's size in pixels.
struct TargetSize {
    uint32_t width, height;
    bool operator==(const TargetSize&) const = default;
};
TargetSize target_size() {
    TargetSize s{};
    REQUIRE_EQ(sl_render_get_target_size(&s.width, &s.height), SL_OK);
    return s;
}
#define CHECK_TARGET(w, h) CHECK(target_size() == (TargetSize{w, h}))

// The main target's pixels.
std::vector<uint8_t> target_pixels() {
    const TargetSize s = target_size();
    std::vector<uint8_t> pixels(size_t{s.width} * s.height * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    return pixels;
}

// A blue quad over the middle half of a red main view, and a port's main loop showing it in a window: the window's
// frame begins, the sink presents the frame and the window presents the sink's target.
class Middle {
  public:
    Middle() : mesh_(quad(-0.5f, -0.5f, 0.5f, 0.5f)), material_(opaque()) {}

    void submit() const {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc main = view({1.0f, 0.0f, 0.0f, 1.0f});
        const sl_view v = sl_frame_view(frame, &main);
        draw(frame, v, mesh_, material_, {0.0f, 0.0f, 1.0f, 1.0f});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }

    // One pass of the loop. The window's size and the settings recorded at its start are the target's from the
    // sink's present.
    void pass(sl_window window) const {
        REQUIRE(sl_window_frame_begin(window) != 0);
        submit();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    }

  private:
    sl_mesh mesh_;
    sl_material material_;
};

// A window of `width` x 480 showing Middle's frame of a logical 640 x 480 with the view starting at column `left`:
// black beside the view, red in it and blue over its middle half.
void check_middle(sl_window window, uint32_t width, uint32_t left) {
    const Pixels p(window, width, 480);
    if (left > 0) {
        CHECK_PIXEL(p, 0, 240, 0, 0, 0, 255);
        CHECK_PIXEL(p, left - 1, 240, 0, 0, 0, 255);
        CHECK_PIXEL(p, left + 640, 240, 0, 0, 0, 255);
        CHECK_PIXEL(p, width - 1, 240, 0, 0, 0, 255);
    }
    CHECK_PIXEL(p, left, 0, 255, 0, 0, 255);
    CHECK_PIXEL(p, left + 639, 479, 255, 0, 0, 255);
    CHECK_PIXEL(p, left + 159, 240, 255, 0, 0, 255);
    CHECK_PIXEL(p, left + 160, 120, 0, 0, 255, 255);
    CHECK_PIXEL(p, left + 479, 359, 0, 0, 255, 255);
    CHECK_PIXEL(p, left + 480, 240, 255, 0, 0, 255);
    CHECK_PIXEL(p, left + 320, 119, 255, 0, 0, 255);
    CHECK_PIXEL(p, left + 320, 360, 255, 0, 0, 255);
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

    sl_window_frame_record records[4];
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
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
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
    REQUIRE_EQ(sl_render_read_pixels(target, sizeof target, 0), SL_OK);
    const uint8_t* middle = target + (size_t{8} * size + 8) * 4;
    CHECK(near({middle[0], middle[1], middle[2], middle[3]}, {255, 0, 0, 255}));

    // Presenting the target again draws nothing, its view having no draws; a window present draws the layer's one
    // draw, its records bound to both stages.
    DrawCounts before = draw_counts();
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK(added_since(before) == (DrawCounts{0, 0, 0, 0, 0, 0, 0}));
    before = draw_counts();
    present(window);
    CHECK(added_since(before) == (DrawCounts{1, 1, 1, 1, 0, 2, 0}));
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
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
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

TEST_CASE("gpu window: the post chain scales the main target into the letterbox by its filter") {
    Library lib;
    Library::start_render();
    // The 16 x 16 target in the middle 64 x 64, four window pixels a texel: the edge falls between columns 31 and 32.
    constexpr uint32_t width = 80, height = 64;
    const sl_window window = virtual_window(width, height);
    const Edge edge;
    auto shown = [&](const Edge& e) {
        e.show(window);
        return Pixels(window, width, height);
    };

    // Bilinear without sharpening is the swapchain's blit: column 31 is 5.875 texels in, 3/8 past texel 5's center.
    const Pixels bilinear = shown(edge);
    CHECK_PIXEL(bilinear, 2, 32, 0, 0, 0, 255); // the bars
    CHECK_PIXEL(bilinear, 20, 32, 255, 255, 255, 255);
    CHECK(bilinear.at(31, 32).r > 140);
    CHECK(bilinear.at(31, 32).r < 180);
    CHECK(bilinear.at(32, 32).r > 76);
    CHECK(bilinear.at(32, 32).r < 116);

    set_post(SL_UPSCALE_POINT);
    const Pixels point = shown(edge);
    CHECK_PIXEL(point, 7, 32, 0, 0, 0, 255);
    CHECK_PIXEL(point, 8, 32, 255, 255, 255, 255);
    CHECK_PIXEL(point, 31, 32, 255, 255, 255, 255);
    CHECK_PIXEL(point, 32, 32, 0, 0, 0, 255);
    CHECK_PIXEL(point, 72, 32, 0, 0, 0, 255);
    // At a whole multiple of the target, sharp bilinear is point.
    set_post(SL_UPSCALE_SHARP_BILINEAR);
    CHECK(shown(edge) == point);

    // Catmull-Rom: 167 and 88, steeper than bilinear's 159 and 96.
    set_post(SL_UPSCALE_BICUBIC);
    const Pixels bicubic = shown(edge);
    CHECK_PIXEL(bicubic, 20, 32, 255, 255, 255, 255);
    CHECK_PIXEL(bicubic, 60, 32, 0, 0, 0, 255);
    CHECK(near(bicubic.at(31, 32), {167, 167, 167, 255}));
    CHECK(near(bicubic.at(32, 32), {88, 88, 88, 255}));

    // FSR 1 steepens the edge: 237 and 87. With RCAS too, and RCAS alone, it keeps white and black exactly and the
    // edge no shallower: they leave no room to sharpen without clipping.
    set_post(SL_UPSCALE_FSR1);
    const Pixels fsr1 = shown(edge);
    CHECK(fsr1.at(31, 32).r > bilinear.at(31, 32).r + 4);
    CHECK(fsr1.at(32, 32).r < bilinear.at(32, 32).r - 4);
    for (const sl_upscale upscale : {SL_UPSCALE_BILINEAR, SL_UPSCALE_FSR1}) {
        set_post(upscale, SL_SHARPEN_RCAS);
        const Pixels p = shown(edge);
        CHECK(p.at(2, 32).r == 0);
        CHECK(p.at(20, 32).r == 255);
        CHECK(p.at(20, 32).a == 255);
        CHECK(p.at(60, 32).r == 0);
        CHECK(p.at(31, 32).r >= bilinear.at(31, 32).r - 1);
        CHECK(p.at(32, 32).r <= bilinear.at(32, 32).r + 1);
    }

    // Between greys RCAS has room: it steepens bilinear's edge and keeps the flat greys.
    const Edge grey(0.75f, 0.25f);
    set_post(SL_UPSCALE_BILINEAR);
    const Pixels soft = shown(grey);
    set_post(SL_UPSCALE_BILINEAR, SL_SHARPEN_RCAS);
    const Pixels sharp = shown(grey);
    CHECK(near(sharp.at(20, 32), soft.at(20, 32)));
    CHECK(near(sharp.at(60, 32), soft.at(60, 32)));
    CHECK(sharp.at(30, 32).r > soft.at(30, 32).r + 2);
    CHECK(sharp.at(33, 32).r < soft.at(33, 32).r - 2);
    // Sharpness near 0 is faint: 1 is the most, and 0 the default.
    sl_post_desc least{};
    least.sharpen = SL_SHARPEN_RCAS;
    least.sharpness = 1.0f / 1024.0f;
    REQUIRE_EQ(sl_render_set_post(&least), SL_OK);
    const Pixels faint = shown(grey);
    CHECK(sharp.at(30, 32).r > faint.at(30, 32).r);

    // NULL: the defaults again. The main target never held any of it.
    REQUIRE_EQ(sl_render_set_post(nullptr), SL_OK);
    CHECK(shown(edge) == bilinear);
    uint8_t target[size * size * 4];
    REQUIRE_EQ(sl_render_read_pixels(target, sizeof target, 0), SL_OK);
    const uint8_t* white = target + (size_t{8} * size + 5) * 4;
    CHECK(near({white[0], white[1], white[2], white[3]}, {255, 255, 255, 255}));
    const uint8_t* black = target + (size_t{8} * size + 6) * 4;
    CHECK(near({black[0], black[1], black[2], black[3]}, {0, 0, 0, 255}));
}

TEST_CASE("gpu window: the post chain averages a target larger than the window, for FSR 1 too") {
    Library lib;
    Library::start_render();
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK); // 32 x 32, white columns 0 to 11
    // 32 / 12 texels a pixel: column 4 covers texels 10.67 to 13.33, half white.
    constexpr uint32_t width = 12, height = 12;
    const sl_window window = virtual_window(width, height);
    const Edge edge;
    set_post(SL_UPSCALE_AREA);
    edge.show(window);
    const Pixels area(window, width, height);
    CHECK_PIXEL(area, 3, 6, 255, 255, 255, 255);
    CHECK_PIXEL(area, 4, 6, 128, 128, 128, 255);
    CHECK_PIXEL(area, 5, 6, 0, 0, 0, 255);

    set_post(SL_UPSCALE_FSR1); // EASU only upscales: area
    edge.show(window);
    CHECK(Pixels(window, width, height) == area);

    set_post(SL_UPSCALE_AREA, SL_SHARPEN_RCAS);
    edge.show(window);
    const Pixels sharpened(window, width, height);
    CHECK_PIXEL(sharpened, 1, 6, 255, 255, 255, 255);
    CHECK_PIXEL(sharpened, 8, 6, 0, 0, 0, 255);
}

TEST_CASE("gpu window: SMAA blends a staircase's steps and leaves the rest, at both presets") {
    Library lib;
    Library::start_render();
    const sl_window window = virtual_window(size, size); // 1:1
    const Edge stairs(slope(), 1.0f, 0.0f);
    const Edge straight;
    stairs.show(window);
    const Pixels hard(window, size, size);
    straight.show(window);
    const Pixels hard_straight(window, size, size);
    CHECK_PIXEL(hard, 9, 9, 0, 0, 0, 255); // the step of row 9 starts at column 10
    CHECK_PIXEL(hard, 10, 9, 255, 255, 255, 255);

    // Each step of 4 becomes a ramp over 6 pixels, the same on every step. The rows above and below are untouched.
    set_post(SL_UPSCALE_BILINEAR, SL_SHARPEN_NONE, SL_ANTIALIAS_SMAA);
    stairs.show(window);
    const Pixels smooth(window, size, size);
    const uint8_t ramp[] = {6, 32, 91, 164, 223, 249};
    for (uint32_t i = 0; i < 6; ++i) {
        CHECK_PIXEL(smooth, 7 + i, 9, ramp[i], ramp[i], ramp[i], 255);
        CHECK_PIXEL(smooth, 3 + i, 10, ramp[i], ramp[i], ramp[i], 255);
    }
    for (uint32_t x = 0; x < size; ++x) {
        CHECK_PIXEL(smooth, x, 7, 0, 0, 0, 255);
        CHECK_PIXEL(smooth, x, 12, 255, 255, 255, 255);
    }
    // A straight edge has no steps to blend.
    straight.show(window);
    CHECK(Pixels(window, size, size) == hard_straight);

    // A larger target remakes SMAA's textures: the same slope, the same ramps.
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK);
    const sl_window large = virtual_window(2 * size, 2 * size);
    stairs.show(large);
    const Pixels doubled(large, 2 * size, 2 * size);
    for (uint32_t i = 0; i < 6; ++i)
        CHECK_PIXEL(doubled, 15 + i, 19, ramp[i], ramp[i], ramp[i], 255);
    REQUIRE_EQ(sl_render_set_scale(1), SL_OK);

    // Steps of 18 levels, 0.07, are below the high preset's edges, 0.1, and above the ultra one's, 0.05.
    const Edge faint(slope(), 0.5f, 0.43f);
    set_post(SL_UPSCALE_BILINEAR);
    faint.show(window);
    const Pixels faint_hard(window, size, size);
    CHECK_PIXEL(faint_hard, 9, 9, 110, 110, 110, 255);
    CHECK_PIXEL(faint_hard, 10, 9, 128, 128, 128, 255);
    set_post(SL_UPSCALE_BILINEAR, SL_SHARPEN_NONE, SL_ANTIALIAS_SMAA);
    faint.show(window);
    CHECK(Pixels(window, size, size) == faint_hard);
    set_post(SL_UPSCALE_BILINEAR, SL_SHARPEN_NONE, SL_ANTIALIAS_SMAA_ULTRA);
    faint.show(window);
    const Pixels faint_smooth(window, size, size);
    CHECK(faint_smooth.at(9, 9).r > 110);
    CHECK(faint_smooth.at(10, 9).r < 128);
    for (uint32_t x = 0; x < size; ++x) {
        CHECK_PIXEL(faint_smooth, x, 7, 110, 110, 110, 255);
        CHECK_PIXEL(faint_smooth, x, 12, 128, 128, 128, 255);
    }
    // At the ultra preset the steps inside ramp as at the high one; only the ends at the image's edges differ, where
    // the longer searches reach them.
    stairs.show(window);
    const Pixels ultra(window, size, size);
    for (uint32_t i = 0; i < 6; ++i) {
        CHECK_PIXEL(ultra, 7 + i, 9, ramp[i], ramp[i], ramp[i], 255);
        CHECK_PIXEL(ultra, 3 + i, 10, ramp[i], ramp[i], ramp[i], 255);
    }

    // NULL: the hard steps again, which the main target held all along.
    REQUIRE_EQ(sl_render_set_post(nullptr), SL_OK);
    stairs.show(window);
    CHECK(Pixels(window, size, size) == hard);
    uint8_t target[size * size * 4];
    REQUIRE_EQ(sl_render_read_pixels(target, sizeof target, 0), SL_OK);
    CHECK_EQ(target[(size_t{9} * size + 9) * 4], 0);
}

namespace {

// "interpolation off presents each frame as it was rendered": 30 frames, each a quad of its own color.
constexpr uint32_t off_frames = 30;
constexpr uint32_t off_empty_ticks = 5;

struct OffScene {
    sl_mesh mesh;
    sl_material material;
};

// Frame k of the scene: the quad's color moves from green to red across the frames, so a blend of two shows.
sl_result submit_off_frame(const OffScene& scene, uint32_t k) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_view_desc main = view({0.0f, 0.0f, 0.25f, 1.0f});
    const sl_view v = sl_frame_view(frame, &main);
    const float t = static_cast<float>(k) / static_cast<float>(off_frames - 1);
    sl_draw_desc desc{};
    desc.mesh = scene.mesh;
    desc.material = scene.material;
    desc.color = {t, 1.0f - t, 0.5f, 1.0f};
    desc.anchor = SL_ANCHOR_CENTER;
    if (sl_frame_draw(frame, v, &desc) != SL_OK)
        return SL_ERROR_INVALID_ARGUMENT;
    return sl_frame_submit(frame);
}

// The game: it starts the runtime at 30 Hz, so it is the tick thread, submits a frame in each of the first 30
// ticks and none in the 5 after, and stops ticking as the 36th begins.
void off_game(const OffScene& scene, std::atomic<int>& started, std::atomic<bool>& failed) {
    sl_runtime_desc rd{};
    rd.tick_rate = {30, 1};
    const bool ok = sl_runtime_start(&rd) == SL_OK;
    started.store(ok ? 1 : -1);
    started.notify_all();
    if (!ok)
        return;
    for (uint32_t count = 1; count <= off_frames + off_empty_ticks + 1; ++count) {
        if (sl_tick_wait(nullptr) != SL_OK) {
            failed.store(true);
            break;
        }
        if (count <= off_frames && submit_off_frame(scene, count - 1) != SL_OK)
            failed.store(true);
    }
}

} // namespace

TEST_CASE("gpu window: interpolation off presents each frame as it was rendered") {
    Library lib;
    Library::start_render();
    const sl_window window = virtual_window(size, size);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.interpolation"), 0), SL_OK);
    const OffScene scene{quad(-0.5f, -0.5f, 0.5f, 0.5f), opaque()};
    // A frame first, which makes the pipeline and applies the setting.
    REQUIRE_EQ(submit_off_frame(scene, 0), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    present(window);

    // The run: the main loop pumps, begins the frame, resolves the latest at the window's alpha and presents, and
    // reads what it presented, until the held frame's fifth present or 10 s.
    std::vector<uint64_t> serials;
    std::vector<Pixels> shown;
    std::atomic<int> started{0};
    std::atomic<bool> failed{false};
    {
        std::thread game(off_game, std::cref(scene), std::ref(started), std::ref(failed));
        started.wait(0);
        uint32_t repeats = 0;
        const uint64_t deadline = sl_time_now_ns() + 10'000'000'000ull;
        while (started.load() == 1 && repeats < off_empty_ticks && serials.size() < 64 && sl_time_now_ns() < deadline) {
            CHECK_EQ(sl_window_pump(), SL_OK);
            const uint64_t ns = sl_window_frame_begin(window);
            REQUIRE(ns != 0);
            const float alpha = sl_window_alpha(window, ns);
            CHECK_EQ(alpha, 1.0f);
            sl_resolved_frame r{};
            REQUIRE_EQ(sl_render_present_resolved(alpha, &r), SL_OK);
            REQUIRE_EQ(sl_window_present(window, alpha), SL_OK);
            if (!serials.empty() && r.serial == serials.back() && r.serial != 1) // 1: the frame before the run
                ++repeats;
            serials.push_back(r.serial);
            shown.emplace_back(window, size, size);
        }
        game.join();
        sl_runtime_stop();
    }
    CHECK_EQ(started.load(), 1);
    CHECK(!failed.load());

    // The reference: each frame presented at alpha 1 right after its submit.
    std::vector<Pixels> reference;
    for (uint32_t k = 0; k < off_frames; ++k) {
        REQUIRE_EQ(submit_off_frame(scene, k), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        present(window);
        reference.emplace_back(window, size, size);
        if (k > 0)
            CHECK(!(reference[k] == reference[k - 1]));
    }

    // The presents before the game's first frame show the frame before the run, serial 1; then each frame once, in
    // order, as the reference shows it, then the last held once for each tick that ended without a frame.
    size_t first = 0;
    while (first < serials.size() && serials[first] == 1)
        ++first;
    REQUIRE_EQ(serials.size() - first, size_t{off_frames + off_empty_ticks});
    for (uint32_t i = 0; i < off_frames + off_empty_ticks; ++i) {
        const uint32_t k = std::min(i, off_frames - 1);
        CHECK_EQ(serials[first + i], uint64_t{2} + k);
        CHECK(shown[first + i] == reference[k]);
    }
}

namespace {

// Frames that copy: frame X(k) draws a quad in a color of its own k over a clear and copies its
// view into a copy target; frame Y draws that target across the whole frame, point sampled, and copies nothing.
struct CopyScene {
    sl_mesh square;
    sl_mesh whole;
    sl_material material;
    sl_texture copied;
};

CopyScene copy_scene() {
    static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                     {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    // The whole frame, its texture's top row at the top.
    const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                              -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc desc{};
    desc.vertex_count = 6;
    desc.vertex_stride = 20;
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.vertices = vertices;
    const sl_mesh whole = sl_mesh_create(&desc);
    REQUIRE(whole.id != 0);
    sl_texture_desc texture{};
    texture.width = texture.height = size;
    texture.format = SL_TEXTURE_RGBA8;
    texture.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copied = sl_texture_create(&texture);
    REQUIRE(copied.id != 0);
    return {quad(-0.5f, -0.5f, 0.5f, 0.5f), whole, opaque(), copied};
}

sl_result submit_copying(const CopyScene& scene, uint32_t k) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_view_desc main = view({0.0f, 0.0f, 0.25f, 1.0f});
    const sl_view v = sl_frame_view(frame, &main);
    const float t = static_cast<float>(k) / 64.0f;
    sl_draw_desc desc{};
    desc.mesh = scene.square;
    desc.material = scene.material;
    desc.color = {t, 1.0f - t, 0.5f, 1.0f};
    sl_copy_desc copy{};
    copy.view = v;
    copy.texture = scene.copied;
    copy.format = SL_COPY_RGBA8;
    if (sl_frame_draw(frame, v, &desc) != SL_OK || sl_frame_copy(frame, &copy) != SL_OK)
        return SL_ERROR_INVALID_ARGUMENT;
    return sl_frame_submit(frame);
}

sl_result submit_copied(const CopyScene& scene) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_view_desc main = view({0.0f, 0.0f, 0.0f, 1.0f});
    const sl_view v = sl_frame_view(frame, &main);
    sl_texture_binding binding{};
    binding.texture = scene.copied;
    binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
    sl_draw_desc desc{};
    desc.mesh = scene.whole;
    desc.material = scene.material;
    desc.color = {1.0f, 1.0f, 1.0f, 1.0f};
    desc.textures = &binding;
    desc.texture_count = 1;
    if (sl_frame_draw(frame, v, &desc) != SL_OK)
        return SL_ERROR_INVALID_ARGUMENT;
    return sl_frame_submit(frame);
}

} // namespace

TEST_CASE("gpu window: a game thread's frames that copy, presented at a third of their rate, run their copies") {
    constexpr uint32_t frames = 120, last = frames / 2; // X(0) to X(59) in the run, X(60) after it
    // The reference: X(60), then Y, each presented at alpha 1 after its submit, by one thread.
    const auto reference = [] {
        Library lib;
        Library::start_render();
        const sl_window window = virtual_window(size, size);
        const CopyScene scene = copy_scene();
        REQUIRE_EQ(submit_copying(scene, last), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        present(window);
        REQUIRE_EQ(submit_copied(scene), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        present(window);
        const Pixels shown(window, size, size);
        CHECK(!near(shown.at(size / 2, size / 2), {0, 0, 0, 255}));
        sl_texture_release(scene.copied);
        return shown;
    }();

    // The run: the game thread submits X and Y in turn, at most two presents ahead of the main thread, which presents
    // through the window at alpha 0.5 once for each three frames submitted.
    Library lib;
    Library::start_render();
    const sl_window window = virtual_window(size, size);
    const CopyScene scene = copy_scene();
    std::atomic<uint32_t> submitted{0}, presented{0};
    std::atomic<bool> failed{false}, stop{false};
    {
        std::thread game([&] {
            for (uint32_t i = 0; i < frames && !stop.load(); ++i) {
                while (i >= 3 * (presented.load() + 2) && !stop.load())
                    std::this_thread::yield();
                if ((i % 2 ? submit_copied(scene) : submit_copying(scene, i / 2)) != SL_OK)
                    failed.store(true);
                submitted.store(i + 1);
            }
        });
        const uint64_t deadline = sl_time_now_ns() + 10'000'000'000ull;
        while (presented.load() < frames / 3 && sl_time_now_ns() < deadline) {
            if (submitted.load() < 3 * (presented.load() + 1)) {
                std::this_thread::yield();
                continue;
            }
            CHECK_EQ(sl_window_pump(), SL_OK);
            CHECK(sl_window_frame_begin(window) != 0);
            CHECK_EQ(sl_render_present(0.5f), SL_OK);
            CHECK_EQ(sl_window_present(window, 0.5f), SL_OK);
            presented.fetch_add(1);
        }
        stop.store(true);
        game.join();
    }
    CHECK(!failed.load());
    CHECK_EQ(submitted.load(), frames);
    CHECK_EQ(presented.load(), frames / 3);

    // The last pair, presented at alpha 1: X(60)'s copy ran, so the window shows the reference.
    REQUIRE_EQ(submit_copying(scene, last), SL_OK);
    REQUIRE_EQ(submit_copied(scene), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    present(window);
    CHECK(Pixels(window, size, size) == reference);
    sl_render_stats st;
    sl_render_get_stats(&st);
    CHECK(st.frames_drawn_unpresented > 0);
    CHECK_EQ(st.problems, 0u);
    sl_texture_release(scene.copied);
}

// ---- The window followed --------------------------------------------------------------------------------------------

TEST_CASE("gpu window: the target follows the window") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(640, 480);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Middle scene;
    scene.pass(window); // makes the pipeline
    scene.pass(window);
    CHECK_TARGET(640, 480);
    check_middle(window, 640, 0);

    // Each size is the target's from the sink's present after the window's frame begins with it: 16:9, 21:9, each
    // wider by an even number of columns with the view in the middle, and 4:3 again.
    struct Step {
        uint32_t width, left;
    };
    TargetSize last{640, 480};
    for (const Step step : {Step{854, 107}, Step{1120, 240}, Step{640, 0}}) {
        REQUIRE_EQ(sl_window_set_size(window, step.width, 480), SL_OK);
        CHECK_PIXEL(Pixels(window, step.width, 480), step.width / 2, 240, 0, 0, 0, 255); // black until a present
        CHECK(target_size() == last);
        REQUIRE(sl_window_frame_begin(window) != 0);
        CHECK(target_size() == last);
        scene.submit();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_TARGET(step.width, 480);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        check_middle(window, step.width, step.left);
        last = {step.width, 480};
    }
}

TEST_CASE("gpu window: widescreen off keeps the logical size") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(640, 480);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting widescreen = sl_settings_find("sonar.video.widescreen");
    REQUIRE(widescreen.id != 0);
    const Middle scene;
    scene.pass(window);
    scene.pass(window);
    const std::vector<uint8_t> narrow = target_pixels();
    REQUIRE_EQ(narrow.size(), size_t{640} * 480 * 4);

    REQUIRE_EQ(sl_window_set_size(window, 1120, 480), SL_OK);
    scene.pass(window);
    CHECK_TARGET(1120, 480);
    check_middle(window, 1120, 240);

    // Off: the target is the 4:3 window's, pixel for pixel, with the window's bars beside it.
    REQUIRE_EQ(sl_settings_set_bool(widescreen, 0), SL_OK);
    CHECK_TARGET(1120, 480);
    scene.pass(window);
    CHECK_TARGET(640, 480);
    CHECK(target_pixels() == narrow);
    check_middle(window, 1120, 240);

    // On again: the window's shape from the next present.
    REQUIRE_EQ(sl_settings_set_bool(widescreen, 1), SL_OK);
    CHECK_TARGET(640, 480);
    scene.pass(window);
    CHECK_TARGET(1120, 480);
    check_middle(window, 1120, 240);
}

TEST_CASE("gpu window: the render scale follows the window") {
    {
        Library lib;
        Library::start_render_at(640, 480);
        const sl_window window = virtual_window(1280, 960);
        REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
        const sl_setting scale = sl_settings_find("sonar.video.render_scale");
        REQUIRE(scale.id != 0);
        const Middle scene;
        // 0, the default: the window's box, here twice the logical size.
        scene.pass(window);
        CHECK_TARGET(1280, 960);
        // A fixed scale, below the window's and above it.
        REQUIRE_EQ(sl_settings_set_int(scale, 1), SL_OK);
        scene.pass(window);
        CHECK_TARGET(640, 480);
        REQUIRE_EQ(sl_settings_set_int(scale, 3), SL_OK);
        scene.pass(window);
        CHECK_TARGET(1920, 1440);
        // The window's again, at 16:9: 854 columns at 2.
        REQUIRE_EQ(sl_settings_set_int(scale, 0), SL_OK);
        REQUIRE_EQ(sl_window_set_size(window, 1708, 960), SL_OK);
        scene.pass(window);
        CHECK_TARGET(1708, 960);
        // The target is the box at its own size, not a whole multiple: a row short of twice the logical height draws
        // 1279 x 959 at the scale 2, and a row past it 1281 x 961 at 3, unless the width binds and the box ends at 960
        // rows.
        REQUIRE_EQ(sl_window_set_size(window, 1280, 959), SL_OK);
        scene.pass(window);
        CHECK_TARGET(1279, 959);
        REQUIRE_EQ(sl_window_set_size(window, 1282, 961), SL_OK);
        scene.pass(window);
        CHECK_TARGET(1281, 961);
        REQUIRE_EQ(sl_window_set_size(window, 1280, 961), SL_OK);
        scene.pass(window);
        CHECK_TARGET(1280, 960);
    }
    {
        // The limit of 16384 a side: the scale is kept and the aspect gives way. 16 x 16 at 128:1 would be 2048
        // columns, 32768 at 16, and is made at the 1024 that fit.
        Library lib;
        Library::start_render();
        const sl_window window = virtual_window(2048, 16);
        REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
        REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 16), SL_OK);
        const Middle scene;
        scene.pass(window);
        CHECK_TARGET(16384, 256);
        // The automatic scale covers the window's 16 rows at 1, with all 2048 columns.
        REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 0), SL_OK);
        scene.pass(window);
        CHECK_TARGET(2048, 16);
    }
    {
        // A scale the logical size does not fit at is the largest it does: 2048 columns take 8.
        Library lib;
        Library::start_render_at(2048, 16);
        const sl_window window = virtual_window(2048, 16);
        REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
        REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 16), SL_OK);
        const Middle scene;
        scene.pass(window);
        CHECK_TARGET(16384, 128);
    }
}

TEST_CASE("gpu window: the widening follows the bound window") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(1280, 720);
    CHECK_EQ(sl_render_get_widening(), 1.0f);
    // From the bind, before the window's first frame and any present: 16:9's 854 columns.
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 854.0f / 640.0f);
    const Middle scene;
    const auto finish = [&] {
        scene.submit();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    // A new size is the widening's as the window's next frame begins, before that frame's present: 21:9's 1120.
    REQUIRE_EQ(sl_window_set_size(window, 1680, 720), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 854.0f / 640.0f);
    REQUIRE(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_render_get_widening(), 1120.0f / 640.0f);
    finish();
    // sonar.video.widescreen is its off switch, read as a frame begins.
    const sl_setting widescreen = sl_settings_find("sonar.video.widescreen");
    REQUIRE(widescreen.id != 0);
    REQUIRE_EQ(sl_settings_set_bool(widescreen, 0), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 1120.0f / 640.0f);
    REQUIRE(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_render_get_widening(), 1.0f);
    finish();
    REQUIRE_EQ(sl_settings_set_bool(widescreen, 1), SL_OK);
    REQUIRE(sl_window_frame_begin(window) != 0);
    CHECK_EQ(sl_render_get_widening(), 1120.0f / 640.0f);
    finish();
    // The window gone, it is the display the target followed last and keeps, until an aspect is asked.
    sl_window_destroy(window);
    CHECK_EQ(sl_render_get_widening(), 1120.0f / 640.0f);
    REQUIRE_EQ(sl_render_set_aspect(4, 3), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 1.0f);
}

TEST_CASE("gpu window: following refuses the explicit calls") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(854, 480);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Middle scene;
    // Bound, with no frame yet: the calls are taken, and what they ask for gives way at the window's first frame.
    CHECK_EQ(sl_render_set_scale(2), SL_OK);
    CHECK_EQ(sl_render_set_aspect(21, 9), SL_OK);
    CHECK_TARGET(640, 480);
    scene.pass(window);
    CHECK_TARGET(854, 480);
    CHECK_EQ(sl_render_set_scale(2), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_aspect(4, 3), SL_ERROR_BUSY);
    scene.pass(window);
    CHECK_TARGET(854, 480);

    // Another window bound: free until its first frame, the target keeping its size.
    const sl_window other = virtual_window(640, 480);
    REQUIRE_EQ(sl_window_settings_bind(other), SL_OK);
    scene.pass(window);
    CHECK_TARGET(854, 480);
    CHECK_EQ(sl_render_set_scale(1), SL_OK);
    scene.pass(other);
    CHECK_TARGET(640, 480);
    CHECK_EQ(sl_render_set_scale(2), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_aspect(16, 9), SL_ERROR_BUSY);

    // Destroyed: the target keeps its last size, and the calls change it again.
    REQUIRE_EQ(sl_window_set_size(other, 854, 480), SL_OK);
    scene.pass(other);
    CHECK_TARGET(854, 480);
    sl_window_destroy(other);
    scene.pass(window);
    CHECK_TARGET(854, 480);
    CHECK_EQ(sl_render_set_scale(2), SL_OK);
    scene.pass(window);
    CHECK_TARGET(1708, 960);
    CHECK_EQ(sl_render_set_aspect(0, 0), SL_OK);
    scene.pass(window);
    CHECK_TARGET(1280, 960);
}

namespace {

// Middle's frame with a 2D layer view over its top-left: green over logical 40 to 120 a side, blue over the left half
// of that. In a 1600 x 960 window showing a 640 x 480 frame at two window pixels a logical one from column 160: the
// main view's blue quad at columns 480 to 1120 and rows 240 to 720, the layer's blue at columns 240 to 320 and green to
// 400, rows 80 to 240.
class Layered {
  public:
    static constexpr uint32_t width = 1600, height = 960;

    Layered() : middle_(quad(-0.5f, -0.5f, 0.5f, 0.5f)), left_(quad(-1.0f, -1.0f, 0.0f, 1.0f)), material_(opaque()) {}

    // Two passes of a port's loop, the first submit making the pipelines, and the window's pixels.
    Pixels shown(sl_window window) const {
        for (int i = 0; i < 2; ++i) {
            REQUIRE(sl_window_frame_begin(window) != 0);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc main = view({1.0f, 0.0f, 0.0f, 1.0f});
            draw(frame, sl_frame_view(frame, &main), middle_, material_, {0.0f, 0.0f, 1.0f, 1.0f});
            sl_view_desc layer = view({0.0f, 1.0f, 0.0f, 1.0f}, SL_TARGET_LAYER);
            layer.viewport = {40.0f, 40.0f, 80.0f, 80.0f, 0.0f, 0.0f};
            draw(frame, sl_frame_view(frame, &layer), left_, material_, {0.0f, 0.0f, 1.0f, 1.0f});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        }
        return Pixels(window, width, height);
    }

  private:
    sl_mesh middle_, left_;
    sl_material material_;
};

// What any draw scale shows of Layered's frame: the bars, the flat colors 3 window pixels or more from an edge of
// the main view's, and the layer's every pixel, drawn at the window's resolution whatever the main target's.
void check_layered(const Pixels& p) {
    CHECK_PIXEL(p, 0, 0, 0, 0, 0, 255);
    CHECK_PIXEL(p, 159, 480, 0, 0, 0, 255);
    CHECK_PIXEL(p, 1440, 480, 0, 0, 0, 255);
    CHECK_PIXEL(p, 1599, 959, 0, 0, 0, 255);
    // The frame's corners, filtered with none of the black past the drawn region.
    CHECK_PIXEL(p, 160, 0, 255, 0, 0, 255);
    CHECK_PIXEL(p, 1439, 0, 255, 0, 0, 255);
    CHECK_PIXEL(p, 160, 959, 255, 0, 0, 255);
    CHECK_PIXEL(p, 1439, 959, 255, 0, 0, 255);
    CHECK_PIXEL(p, 476, 480, 255, 0, 0, 255);
    CHECK_PIXEL(p, 483, 480, 0, 0, 255, 255);
    CHECK_PIXEL(p, 800, 243, 0, 0, 255, 255);
    CHECK_PIXEL(p, 1116, 716, 0, 0, 255, 255);
    CHECK_PIXEL(p, 1123, 480, 255, 0, 0, 255);
    CHECK_PIXEL(p, 800, 723, 255, 0, 0, 255);
    CHECK_PIXEL(p, 240, 80, 0, 0, 255, 255);
    CHECK_PIXEL(p, 319, 239, 0, 0, 255, 255);
    CHECK_PIXEL(p, 320, 80, 0, 255, 0, 255);
    CHECK_PIXEL(p, 399, 239, 0, 255, 0, 255);
    CHECK_PIXEL(p, 236, 160, 255, 0, 0, 255);
    CHECK_PIXEL(p, 403, 160, 255, 0, 0, 255);
    CHECK_PIXEL(p, 300, 76, 255, 0, 0, 255);
    CHECK_PIXEL(p, 300, 243, 255, 0, 0, 255);
}

bool within(Rgba a, Rgba b, int tolerance) {
    return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance &&
           std::abs(a.a - b.a) <= tolerance;
}

uint32_t draw_scale() {
    sl_render_stats st;
    sl_render_get_stats(&st);
    return st.draw_scale;
}

} // namespace

TEST_CASE("gpu window: below the render scale the window shows the drawn region where it shows the whole target") {
    Library lib;
    Library::start_render_at(640, 480);
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK); // 1280 x 960, a window pixel a target pixel at the render scale
    const sl_window window = virtual_window(Layered::width, Layered::height);
    const Layered scene;

    // The blit: at the render scale the target as it is.
    const Pixels ceiling = scene.shown(window);
    CHECK_EQ(draw_scale(), 32u);
    check_layered(ceiling);
    CHECK_PIXEL(ceiling, 479, 480, 255, 0, 0, 255);
    CHECK_PIXEL(ceiling, 480, 480, 0, 0, 255, 255);
    CHECK_PIXEL(ceiling, 800, 239, 255, 0, 0, 255);
    CHECK_PIXEL(ceiling, 800, 240, 0, 0, 255, 255);
    // At 1.5x the 960 x 720 drawn region is scaled by 4/3 into the same box: window column 479 samples the region at
    // 239.625, an eighth of the way from the last red column's center to the first blue's, and 480 at 240.375.
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    const Pixels lowered = scene.shown(window);
    CHECK_EQ(draw_scale(), 24u);
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.drawn_width, 960u);
    CHECK_EQ(layout.drawn_height, 720u);
    check_layered(lowered);
    CHECK(within(lowered.at(479, 480), {223, 0, 32, 255}, 3));
    CHECK(within(lowered.at(480, 480), {32, 0, 223, 255}, 3));
    CHECK(within(lowered.at(800, 239), {223, 0, 32, 255}, 3));
    CHECK(within(lowered.at(800, 240), {32, 0, 223, 255}, 3));
    CHECK(!(lowered == ceiling));
    // The render scale's own, and 0, are the render scale's frame.
    REQUIRE_EQ(sl_render_set_draw_scale(32), SL_OK);
    CHECK(scene.shown(window) == ceiling);
    REQUIRE_EQ(sl_render_set_draw_scale(0), SL_OK);
    CHECK(scene.shown(window) == ceiling);

    // The post chain, from a copy of the drawn region. Point maps window column x to the region's column
    // floor((x - 160 + 0.5) * 3 / 4), so edges on whole logical pixels at 1.5x land where they do at 2x: here every
    // pixel is the render scale's.
    set_post(SL_UPSCALE_POINT);
    const Pixels point = scene.shown(window);
    CHECK(point == ceiling);
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    CHECK(scene.shown(window) == ceiling);
    // Catmull-Rom keeps the flat colors and steepens the edge past bilinear's.
    set_post(SL_UPSCALE_BICUBIC);
    const Pixels bicubic = scene.shown(window);
    check_layered(bicubic);
    CHECK(bicubic.at(479, 480).r > lowered.at(479, 480).r);
    CHECK(bicubic.at(480, 480).r < lowered.at(480, 480).r);
    // The bilinear chain is the blit's again.
    set_post(SL_UPSCALE_BILINEAR);
    CHECK(scene.shown(window) == lowered);
}

TEST_CASE("gpu window: dynamic resolution follows the bound window's setting") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(1280, 960);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting dynamic = sl_settings_find("sonar.video.dynamic_resolution");
    REQUIRE(dynamic.id != 0);
    CHECK_EQ(sl_settings_get_bool(dynamic), 0);
    // A 20 Hz limiter, so the target is 50 ms: far past a light frame on any GPU, however loaded the host.
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.pacing"), "limiter"), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.frame_limit"), 20), SL_OK);
    const Middle scene;
    auto stats = [] {
        sl_render_stats st;
        sl_render_get_stats(&st);
        return st;
    };

    // Off: the render scale's frame, with nothing timed.
    for (int i = 0; i < 2; ++i)
        scene.pass(window);
    CHECK_TARGET(1280, 960);
    const Pixels off_window(window, 1280, 960);
    CHECK_PIXEL(off_window, 0, 0, 255, 0, 0, 255);
    CHECK_PIXEL(off_window, 319, 480, 255, 0, 0, 255);
    CHECK_PIXEL(off_window, 320, 240, 0, 0, 255, 255);
    CHECK_PIXEL(off_window, 959, 719, 0, 0, 255, 255);
    CHECK_PIXEL(off_window, 960, 480, 255, 0, 0, 255);
    const std::vector<uint8_t> off = target_pixels();
    CHECK_EQ(stats().resolution_target_ns, uint64_t{0});
    CHECK_EQ(stats().presents_timed, uint64_t{0});
    CHECK_EQ(stats().draw_scale, 32u);
    // A host's fixed draw scale holds while the window is followed and the setting is off; its own target does not:
    // the window's pacing gives it.
    CHECK_EQ(sl_render_set_draw_scale(20), SL_OK);
    scene.pass(window);
    CHECK_EQ(stats().draw_scale, 20u);
    CHECK_EQ(sl_render_set_draw_scale(0), SL_OK);
    CHECK_EQ(sl_render_set_dynamic_resolution(1000000), SL_ERROR_BUSY);
    scene.pass(window);
    CHECK_EQ(stats().draw_scale, 32u);

    // On, from the window's next frame: its period is the target, the clock times each present, and a light frame
    // fits at the render scale, drawn as it is with the setting off.
    REQUIRE_EQ(sl_settings_set_bool(dynamic, 1), SL_OK);
    for (int i = 0; i < 8; ++i)
        scene.pass(window);
    const sl_render_stats on = stats();
    CHECK_EQ(on.resolution_target_ns, uint64_t{50000000});
    CHECK(on.presents_timed > 0u);
    CHECK(on.gpu_present_ns > 0u);
    CHECK_EQ(on.draw_scale_changes, uint64_t{0});
    CHECK_EQ(on.draw_scale, 32u);
    CHECK(target_pixels() == off);
    CHECK(Pixels(window, 1280, 960) == off_window);
    CHECK_EQ(sl_render_set_draw_scale(20), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_dynamic_resolution(0), SL_ERROR_BUSY);

    // Off again: the clock stops from the next frame, and a fixed draw scale is the host's again.
    REQUIRE_EQ(sl_settings_set_bool(dynamic, 0), SL_OK);
    scene.pass(window);
    CHECK_EQ(stats().resolution_target_ns, uint64_t{0});
    const uint64_t timed = stats().presents_timed;
    scene.pass(window);
    scene.pass(window);
    CHECK_EQ(stats().presents_timed, timed);
    CHECK_EQ(sl_render_set_draw_scale(20), SL_OK);
}

TEST_CASE("gpu window: dynamic resolution times a window not bound once a present") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(640, 480);
    // The host's target, no window followed: each present is reported at its draw's close, and the window's present
    // of it, closed too, is passed over.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(1'000'000'000), SL_OK);
    const Middle scene;
    for (int i = 0; i < 24; ++i)
        scene.pass(window);
    sl_render_stats st;
    sl_render_get_stats(&st);
    CHECK_EQ(st.resolution_target_ns, uint64_t{1'000'000'000});
    CHECK(st.presents_timed > 0u);
    CHECK(st.presents_timed <= 24u);
    CHECK_EQ(st.draw_scale_changes, uint64_t{0});
    REQUIRE_EQ(sl_render_set_dynamic_resolution(0), SL_OK);
}

TEST_CASE("gpu window: the 2D follows the settings") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(640, 480); // 4:3: the game's 640 columns, a window pixel each
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting ui_scale = sl_settings_find("sonar.video.ui_scale");
    REQUIRE(ui_scale.id != 0);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 1), SL_OK);
    const sl_material material = opaque();
    // Each 80 columns by 60 rows at the frame's right edge: the main target's in the frame's last rows, 420 to 480,
    // and the layer's in the rows 300 to 360.
    const sl_mesh low = quad(0.75f, -1.0f, 1.0f, -0.75f);
    const sl_mesh high = quad(0.75f, -0.5f, 1.0f, -0.25f);
    // One pass of a port's loop: a stretched view of the world, and a 2D view anchored right and bottom in the main
    // target, blue, and in the layer, green.
    const auto pass = [&](bool with_window = true) {
        if (with_window)
            REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc world = view({0.5f, 0.5f, 0.5f, 1.0f});
        world.anchor = SL_ANCHOR_STRETCH;
        (void)sl_frame_view(frame, &world);
        for (const uint32_t target : {uint32_t{SL_TARGET_MAIN}, uint32_t{SL_TARGET_LAYER}}) {
            const bool main = target == SL_TARGET_MAIN;
            sl_view_desc hud = view({}, target);
            hud.flags = SL_VIEW_2D;
            hud.anchor = static_cast<sl_anchor>(SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM);
            const sl_view v = sl_frame_view(frame, &hud);
            REQUIRE(v.id != 0);
            draw(frame, v, main ? low : high, material, main ? sl_vec4{0, 0, 1, 1} : sl_vec4{0, 1, 0, 1});
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        if (with_window)
            REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    struct Box {
        uint32_t x0, y0, x1, y1;
    };
    // The window's pixels that are `color` outside the box, or are not inside it.
    const auto misplaced = [](const Pixels& p, uint32_t width, Rgba color, Box box) {
        uint32_t count = 0;
        for (uint32_t y = 0; y < 480; ++y)
            for (uint32_t x = 0; x < width; ++x) {
                const bool inside = x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1;
                count += near(p.at(x, y), color) != inside;
            }
        return count;
    };
    // What the window shows, the main target's rectangle and the layer's each in its box, and the sink's layout.
    const auto check = [&](uint32_t width, Box main_at, Box layer_at, uint32_t scale) {
        const Pixels p(window, width, 480);
        CHECK_EQ(misplaced(p, width, {0, 0, 255, 255}, main_at), 0u);
        CHECK_EQ(misplaced(p, width, {0, 255, 0, 255}, layer_at), 0u);
        sl_target_layout layout{};
        REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
        CHECK_EQ(layout.added_columns, width - 640);
        CHECK_EQ(layout.ui_scale, scale);
    };

    // At 4:3 the console's places, at the game's size; at 16:9 and 21:9, from the present that shows each size,
    // against the window's right edge.
    pass();
    check(640, {560, 420, 640, 480}, {560, 300, 640, 360}, 100);
    REQUIRE_EQ(sl_window_set_size(window, 854, 480), SL_OK);
    pass();
    check(854, {774, 420, 854, 480}, {774, 300, 854, 360}, 100);
    REQUIRE_EQ(sl_window_set_size(window, 1120, 480), SL_OK);
    pass();
    check(1120, {1040, 420, 1120, 480}, {1040, 300, 1120, 360}, 100);

    // The scale changed is the next frame's: nothing moves before its present, and then both stand at half size
    // against the window's edge and the bottom row, at each size again.
    REQUIRE_EQ(sl_settings_set_int(ui_scale, 50), SL_OK);
    check(1120, {1040, 420, 1120, 480}, {1040, 300, 1120, 360}, 100);
    pass();
    check(1120, {1080, 450, 1120, 480}, {1080, 390, 1120, 420}, 50);
    REQUIRE_EQ(sl_window_set_size(window, 854, 480), SL_OK);
    pass();
    check(854, {814, 450, 854, 480}, {814, 390, 854, 420}, 50);
    REQUIRE_EQ(sl_window_set_size(window, 640, 480), SL_OK);
    pass();
    check(640, {600, 450, 640, 480}, {600, 390, 640, 420}, 50);

    // A maximized window, 2560 x 1369: 898 columns, each window pixel 2.85 of the frame's, the main
    // target's rectangle in the window's bottom right corner, by pixels clear of its edges' filtering.
    REQUIRE_EQ(sl_window_set_size(window, 2560, 1369), SL_OK);
    const auto corner = [&](uint32_t inside_x, uint32_t inside_y, uint32_t outside_x, uint32_t outside_y) {
        const Pixels p(window, 2560, 1369);
        const Rgba blue{0, 0, 255, 255};
        CHECK(near(p.at(2559, 1360), blue));
        CHECK(near(p.at(inside_x, inside_y), blue));
        CHECK(!near(p.at(outside_x, 1360), blue));
        CHECK(!near(p.at(2559, outside_y), blue));
        sl_target_layout layout{};
        REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
        CHECK_EQ(layout.added_columns, 258u);
    };
    pass();
    corner(2452, 1290, 2440, 1278); // the columns 858 to 898 and the rows 450 to 480: x 2446 on, y 1283 on
    REQUIRE_EQ(sl_settings_set_int(ui_scale, 100), SL_OK);
    pass();
    corner(2340, 1210, 2326, 1190); // the columns 818 to 898 and the rows 420 to 480: x 2332 on, y 1197 on

    // At 150, from the next present, the corners grow half again about the window's bottom right corner: at 21:9
    // the main target's rectangle from column 1000 and row 390, the layer's rows 210 to 300; and again after a
    // re-fit to 4:3, from column 520.
    REQUIRE_EQ(sl_window_set_size(window, 1120, 480), SL_OK);
    pass();
    REQUIRE_EQ(sl_settings_set_int(ui_scale, 150), SL_OK);
    check(1120, {1040, 420, 1120, 480}, {1040, 300, 1120, 360}, 100);
    pass();
    check(1120, {1000, 390, 1120, 480}, {1000, 210, 1120, 300}, 150);
    REQUIRE_EQ(sl_window_set_size(window, 640, 480), SL_OK);
    pass();
    check(640, {520, 390, 640, 480}, {520, 210, 640, 300}, 150);
    CHECK_EQ(sl_render_set_ui_scale(150), SL_ERROR_BUSY);

    // In the narrow window the view's frame begins 320 columns and 240 rows before the window's top-left, and its
    // scissors are held inside the target and the window's box: the main target's view cut to the frame's top-left
    // quarter draws the columns 0 to 160 and rows 0 to 120, the layer's cut to the bottom-right quarter the rest of
    // the window from column 160 and row 120.
    const sl_mesh whole = quad(-1.0f, -1.0f, 1.0f, 1.0f);
    const auto pass_cut = [&] {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc world = view({0.5f, 0.5f, 0.5f, 1.0f});
        world.anchor = SL_ANCHOR_STRETCH;
        (void)sl_frame_view(frame, &world);
        for (const uint32_t target : {uint32_t{SL_TARGET_MAIN}, uint32_t{SL_TARGET_LAYER}}) {
            const bool main = target == SL_TARGET_MAIN;
            sl_view_desc hud = view({}, target);
            hud.flags = SL_VIEW_2D;
            hud.anchor = static_cast<sl_anchor>(SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM);
            hud.scissor = main ? sl_rect{0, 0, 320, 240} : sl_rect{320, 240, 320, 240};
            const sl_view v = sl_frame_view(frame, &hud);
            REQUIRE(v.id != 0);
            draw(frame, v, whole, material, main ? sl_vec4{0, 0, 1, 1} : sl_vec4{0, 1, 0, 1});
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    pass_cut();
    check(640, {0, 0, 160, 120}, {160, 120, 640, 480}, 150);
    REQUIRE_EQ(sl_settings_set_int(ui_scale, 100), SL_OK);
    pass();
    check(640, {560, 420, 640, 480}, {560, 300, 640, 360}, 100);
    REQUIRE_EQ(sl_window_set_size(window, 2560, 1369), SL_OK);
    pass();

    // While it follows the window the sink refuses the call, and with the window gone it keeps what it followed
    // last until a port asks again.
    REQUIRE_EQ(sl_settings_set_int(ui_scale, 50), SL_OK);
    pass();
    CHECK_EQ(sl_render_set_ui_scale(100), SL_ERROR_BUSY);
    sl_window_destroy(window);
    pass(false);
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.added_columns, 258u);
    CHECK_EQ(layout.ui_scale, 50u);
    CHECK_EQ(sl_render_set_ui_scale(100), SL_OK);
    pass(false);
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.ui_scale, 100u);
}

namespace {

// A port's main loop showing one mesh, lit on a dark ground, in a window: the window's frame begins, the sink presents
// the frame and the window presents the sink's target.
class Shape {
  public:
    Shape(sl_mesh mesh, sl_vec4 light, sl_vec4 dark) : mesh_(mesh), material_(opaque()), light_(light), dark_(dark) {}

    void pass(sl_window window) const {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc main = view(dark_);
        draw(frame, sl_frame_view(frame, &main), mesh_, material_, light_);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    }

  private:
    sl_mesh mesh_;
    sl_material material_;
    sl_vec4 light_, dark_;
};

// A quad of four sloped edges, wound counter-clockwise.
sl_mesh slopes() {
    static const sl_vertex_attribute position[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    const float v[] = {-0.8f, -0.6f, 0.5f, 0.9f, -0.2f, 0.5f, 0.3f,  0.8f, 0.5f,
                       -0.8f, -0.6f, 0.5f, 0.3f, 0.8f,  0.5f, -0.5f, 0.4f, 0.5f};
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

} // namespace

TEST_CASE("gpu window: the picture follows the settings") {
    constexpr uint32_t width = 400, height = 300; // two and a half window pixels a texel at render scale 1
    const sl_vec4 light{1.0f, 0.8f, 0.2f, 1.0f}, dark{0.05f, 0.1f, 0.3f, 1.0f};
    // What a window that is not bound shows of the frame: by the chain the sink starts with, and by the one the
    // settings below ask for, set by the call. The sharpness setting's default is 87 percent.
    std::vector<Pixels> reference;
    {
        Library lib;
        Library::start_render_at(160, 120);
        const sl_window window = virtual_window(width, height);
        const Shape scene(slopes(), light, dark);
        scene.pass(window);
        reference.emplace_back(window, width, height);
        sl_post_desc chain{};
        chain.antialias = SL_ANTIALIAS_SMAA;
        chain.upscale = SL_UPSCALE_FSR1;
        chain.sharpen = SL_SHARPEN_RCAS;
        chain.sharpness = 0.87f;
        REQUIRE_EQ(sl_render_set_post(&chain), SL_OK);
        scene.pass(window);
        reference.emplace_back(window, width, height);
    }
    const Pixels& plain = reference[0];
    const Pixels& chained = reference[1];
    CHECK(!(chained == plain));

    Library lib;
    Library::start_render_at(160, 120);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 1), SL_OK);
    const Shape scene(slopes(), light, dark);
    scene.pass(window);
    CHECK_TARGET(160, 120);
    CHECK(Pixels(window, width, height) == plain);

    // Set, the three are the next frame's: the window's present before the sink's shows the old picture, and the one
    // after it the chain's.
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.antialiasing"), "smaa"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.upscale"), "fsr1"), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.sharpen"), "rcas"), SL_OK);
    present(window);
    CHECK(Pixels(window, width, height) == plain);
    scene.pass(window);
    CHECK(Pixels(window, width, height) == chained);

    // While it follows the window the sink refuses the call, after its check of the chain.
    sl_post_desc valid{};
    valid.upscale = SL_UPSCALE_POINT;
    CHECK_EQ(sl_render_set_post(&valid), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_post(nullptr), SL_ERROR_BUSY);
    sl_post_desc refused{};
    refused.sharpness = 2.0f;
    CHECK_EQ(sl_render_set_post(&refused), SL_ERROR_INVALID_ARGUMENT);
    scene.pass(window);
    CHECK(Pixels(window, width, height) == chained);

    // With the window gone the sink keeps the chain it followed last, which another window shows, until the call asks
    // again.
    const sl_window other = virtual_window(width, height);
    sl_window_destroy(window);
    scene.pass(other);
    CHECK(Pixels(other, width, height) == chained);
    CHECK_EQ(sl_render_set_post(nullptr), SL_OK);
    scene.pass(other);
    CHECK(Pixels(other, width, height) == plain);
}

TEST_CASE("gpu window: the samples follow the setting") {
    constexpr uint32_t width = 400, height = 300;
    const sl_vec4 light{1.0f, 0.8f, 0.2f, 1.0f}, dark{0.05f, 0.1f, 0.3f, 1.0f};
    const auto samples = [] {
        uint32_t got = 0;
        REQUIRE_EQ(sl_render_get_samples(&got), SL_OK);
        return got;
    };
    // The count a library started at 4 gives, and what a window that is not bound shows of the frame: at one sample,
    // and after the call asks for 4.
    uint32_t four = 0;
    {
        Library lib;
        Library::start_render_at(160, 120, 4);
        four = samples();
    }
    std::vector<Pixels> reference;
    {
        Library lib;
        Library::start_render_at(160, 120);
        const sl_window window = virtual_window(width, height);
        const Shape scene(slopes(), light, dark);
        scene.pass(window);
        reference.emplace_back(window, width, height);
        REQUIRE_EQ(sl_render_set_samples(4), SL_OK);
        scene.pass(window);
        CHECK_EQ(samples(), four);
        reference.emplace_back(window, width, height);
    }
    const Pixels& plain = reference[0];
    const Pixels& smoothed = reference[1];
    CHECK((four == 1 || !(smoothed == plain)));

    Library lib;
    Library::start_render_at(160, 120);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 1), SL_OK);
    const Shape scene(slopes(), light, dark);
    scene.pass(window);
    CHECK_TARGET(160, 120);
    CHECK_EQ(samples(), 1u);
    CHECK(Pixels(window, width, height) == plain);

    // Set, the count is the next frame's: the window's present before the sink's shows the old picture, and the one
    // after it the frame drawn with the count.
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.msaa"), "4x"), SL_OK);
    present(window);
    CHECK_EQ(samples(), 1u);
    CHECK(Pixels(window, width, height) == plain);
    scene.pass(window);
    CHECK_EQ(samples(), four);
    CHECK_TARGET(160, 120);
    CHECK(Pixels(window, width, height) == smoothed);

    // While it follows the window the sink refuses the call, after its check of the count.
    CHECK_EQ(sl_render_set_samples(2), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_samples(3), SL_ERROR_INVALID_ARGUMENT);
    scene.pass(window);
    CHECK_EQ(samples(), four);
    CHECK(Pixels(window, width, height) == smoothed);

    // With the window gone the sink keeps the count it followed last, which another window shows, until the call asks
    // again.
    const sl_window other = virtual_window(width, height);
    sl_window_destroy(window);
    scene.pass(other);
    CHECK_EQ(samples(), four);
    CHECK(Pixels(other, width, height) == smoothed);
    CHECK_EQ(sl_render_set_samples(1), SL_OK);
    scene.pass(other);
    CHECK_EQ(samples(), 1u);
    CHECK(Pixels(other, width, height) == plain);
}

TEST_CASE("gpu window: specialized shaders follow the setting") {
    constexpr uint32_t width = 96, height = 72;
    Library lib;
    Library::start_render();
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting setting = sl_settings_find("sonar.video.specialized_shaders");
    REQUIRE(setting.id != 0);
    CHECK_EQ(sl_settings_get_bool(setting), 1);

    // A classic material of one stage, three quarters of white, on the left half of a dark ground.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_3_4;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_material_desc material{};
    material.combiner = &combiner;
    const sl_material classic = sl_material_create(&material);
    REQUIRE(classic.id != 0);
    const sl_mesh left = quad(-1.0f, -1.0f, 0.0f, 1.0f);
    const sl_view_desc main = view({0.05f, 0.1f, 0.3f, 1.0f});
    const auto present_frame = [&] {
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    // A port's loop, once: the window's frame begins, the game's frame is submitted, the sink presents it and the
    // window presents the sink's target. Its return is how many of its draws specialized pipelines drew.
    const auto pass = [&](sl_window shown) {
        sl_render_stats before{}, after{};
        sl_render_get_stats(&before);
        REQUIRE(sl_window_frame_begin(shown) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        draw(frame, sl_frame_view(frame, &main), left, classic, {1.0f, 1.0f, 1.0f, 1.0f});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(shown, 1.0f), SL_OK);
        sl_render_get_stats(&after);
        CHECK_EQ(after.draws - before.draws, 1u);
        return after.draws_specialized - before.draws_specialized;
    };
    const auto specialized = [] {
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.draws_specialized;
    };

    // The sink takes the window's switch at its first present: the frame submitted before it asked for no
    // specialized pipeline, and the general shader draws it. The next frame asks, waits, and is drawn by it.
    CHECK_EQ(pass(window), 0u);
    const Pixels general(window, width, height);
    // The target is square in the window's middle, between bars.
    CHECK_PIXEL(general, 20, 36, 191, 191, 191, 255);
    CHECK_PIXEL(general, 60, 36, 13, 26, 77, 255);
    CHECK_EQ(pass(window), 1u);
    CHECK(Pixels(window, width, height) == general);
    sl_render_stats stats{};
    sl_render_get_stats(&stats);
    CHECK_EQ(stats.pipelines_specialized, 1u);
    CHECK_EQ(stats.pipelines_specializing, 0u);

    // While it follows the window the sink refuses the call.
    CHECK_EQ(sl_render_set_specialized_shaders(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_specialized_shaders(1), SL_ERROR_BUSY);
    CHECK_EQ(pass(window), 1u);

    // Set off, the switch is the window's next frame's: a present before it is still drawn by the specialized
    // pipeline, and that frame and those after it by the general shader, the same picture.
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    const uint64_t before = specialized();
    present_frame();
    CHECK_EQ(specialized() - before, 1u);
    CHECK_EQ(pass(window), 0u);
    CHECK(Pixels(window, width, height) == general);
    CHECK_EQ(pass(window), 0u);
    present_frame();
    CHECK_EQ(specialized() - before, 1u);
    // On again: the pipeline is made already, so the frame that applies it is drawn by it.
    REQUIRE_EQ(sl_settings_set_bool(setting, 1), SL_OK);
    CHECK_EQ(pass(window), 1u);
    CHECK(Pixels(window, width, height) == general);
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    CHECK_EQ(pass(window), 0u);

    // With the window gone the sink keeps the switch it followed last, off, until the call asks again.
    const sl_window other = virtual_window(width, height);
    sl_window_destroy(window);
    CHECK_EQ(pass(other), 0u);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    CHECK_EQ(pass(other), 1u);
    CHECK(Pixels(other, width, height) == general);
    REQUIRE_EQ(sl_render_set_specialized_shaders(0), SL_OK);
    CHECK_EQ(pass(other), 0u);
    CHECK(Pixels(other, width, height) == general);
}

TEST_CASE("gpu window: exact materials follow the setting") {
    constexpr uint32_t width = 96, height = 72;
    Library lib;
    Library::start_render();
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting setting = sl_settings_find("sonar.video.exact_materials");
    REQUIRE(setting.id != 0);
    CHECK_EQ(sl_settings_get_bool(setting), 0);

    // Two stages, on the left half of a dark ground: the first writes three quarters of white twice, unclamped, to
    // a register; the second takes it as its a. GX keeps a's low 8 bits, 382's 126; in floats it is clamped to 1.
    sl_combiner_desc combiner{};
    combiner.stage_count = 2;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_2, 0,          SL_TEVREG0};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[1].color = {SL_CC_C0,   SL_CC_ZERO,    SL_CC_ZERO, SL_CC_ZERO, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[1].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_APREV, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_3_4;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    for (sl_combiner_stage& stage : combiner.stages) {
        stage.texture = SL_COMBINER_NO_TEXTURE;
        stage.channel = SL_COLOR0A0;
    }
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_material_desc material{};
    material.combiner = &combiner;
    const sl_material classic = sl_material_create(&material);
    REQUIRE(classic.id != 0);
    const sl_mesh left = quad(-1.0f, -1.0f, 0.0f, 1.0f);
    const sl_view_desc main = view({0.05f, 0.1f, 0.3f, 1.0f});
    // A port's loop, once. Its return is how many of its draws specialized pipelines drew.
    const auto pass = [&](sl_window shown) {
        sl_render_stats before{}, after{};
        sl_render_get_stats(&before);
        REQUIRE(sl_window_frame_begin(shown) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        draw(frame, sl_frame_view(frame, &main), left, classic, {1.0f, 1.0f, 1.0f, 1.0f});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(shown, 1.0f), SL_OK);
        sl_render_get_stats(&after);
        CHECK_EQ(after.draws - before.draws, 1u);
        return after.draws_specialized - before.draws_specialized;
    };
    const auto made = [] {
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.pipelines_specialized;
    };

    // The first frame is drawn by the general shader, GX's steps; the next by a specialized pipeline, in floats.
    CHECK_EQ(pass(window), 0u);
    const Pixels steps(window, width, height);
    CHECK_PIXEL(steps, 20, 36, 126, 126, 126, 255);
    CHECK_PIXEL(steps, 60, 36, 13, 26, 77, 255);
    CHECK_EQ(pass(window), 1u);
    const Pixels floats(window, width, height);
    CHECK_PIXEL(floats, 20, 36, 255, 255, 255, 255);
    CHECK_PIXEL(floats, 60, 36, 13, 26, 77, 255);
    CHECK_EQ(made(), 1u);

    // While it follows the window the sink refuses the call.
    CHECK_EQ(sl_render_set_exact_materials(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_exact_materials(1), SL_ERROR_BUSY);

    // On, the frame that applies it asked for the floats' pipeline, and the general shader draws it; the next asks
    // for one in GX's steps, waits, and is drawn by it, the general shader's picture. Off again, the floats'
    // pipeline is made already, so the frame that applies it is drawn by it. The list keeps both.
    REQUIRE_EQ(sl_settings_set_bool(setting, 1), SL_OK);
    CHECK_EQ(pass(window), 0u);
    CHECK(Pixels(window, width, height) == steps);
    CHECK_EQ(pass(window), 1u);
    CHECK(Pixels(window, width, height) == steps);
    CHECK_EQ(made(), 2u);
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    CHECK_EQ(pass(window), 1u);
    CHECK(Pixels(window, width, height) == floats);
    CHECK_EQ(made(), 2u);

    // With the window gone the sink keeps the choice it followed last, floats, until the call asks again.
    const sl_window other = virtual_window(width, height);
    sl_window_destroy(window);
    CHECK_EQ(pass(other), 1u);
    CHECK(Pixels(other, width, height) == floats);
    REQUIRE_EQ(sl_render_set_exact_materials(1), SL_OK);
    CHECK_EQ(pass(other), 1u);
    CHECK(Pixels(other, width, height) == steps);
    CHECK_EQ(made(), 2u);
}

TEST_CASE("gpu window: smoothed text follows the setting, for text draws alone") {
    constexpr uint32_t width = 96, height = 72;
    Library lib;
    Library::start_render();
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting setting = sl_settings_find("sonar.video.smooth_text");
    REQUIRE(setting.id != 0);
    CHECK_EQ(sl_settings_get_bool(setting), 0);

    // One stage of konst white over the left half, drawn as text and not.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_1;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_material_desc material{};
    material.combiner = &combiner;
    const sl_material classic = sl_material_create(&material);
    REQUIRE(classic.id != 0);
    const sl_mesh left = quad(-1.0f, -1.0f, 0.0f, 1.0f);
    const sl_view_desc main = view({0.05f, 0.1f, 0.3f, 1.0f});
    // A port's loop, once, with the draw marked as text or not.
    const auto pass = [&](bool text) {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_draw_desc d{};
        d.mesh = left;
        d.material = classic;
        d.color = {1.0f, 1.0f, 1.0f, 1.0f};
        d.flags = text ? SL_DRAW_TEXT : 0u;
        REQUIRE_EQ(sl_frame_draw(frame, sl_frame_view(frame, &main), &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    const auto made = [] {
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.pipelines_specialized;
    };

    // Off, text asks for the pipeline every draw of the material does.
    pass(false);
    pass(false);
    const Pixels plain(window, width, height);
    CHECK_PIXEL(plain, 20, 36, 255, 255, 255, 255);
    CHECK_EQ(made(), 1u);
    pass(true);
    CHECK_EQ(made(), 1u);
    // While it follows the window the sink refuses the call.
    CHECK_EQ(sl_render_set_smooth_text(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_smooth_text(1), SL_ERROR_BUSY);
    // On, the text draw asks for a pipeline of its own, the other draw still for the first. This stage reads no
    // texture, so the pictures are the same.
    REQUIRE_EQ(sl_settings_set_bool(setting, 1), SL_OK);
    pass(false);
    CHECK_EQ(made(), 1u);
    pass(true);
    pass(true);
    CHECK_EQ(made(), 2u);
    CHECK(Pixels(window, width, height) == plain);
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    pass(true);
    CHECK_EQ(made(), 2u);
    CHECK(Pixels(window, width, height) == plain);
}

TEST_CASE("gpu window: smoothed cutouts follow the setting, on a multisampled target alone") {
    constexpr uint32_t width = 96, height = 72;
    Library lib;
    Library::start_render();
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting setting = sl_settings_find("sonar.video.smooth_cutouts");
    REQUIRE(setting.id != 0);
    CHECK_EQ(sl_settings_get_bool(setting), 1);

    // One stage of konst white over the left half, opaque, kept where its alpha is over 127: a cutout whose alpha is
    // the same everywhere, so its test decides each pixel whole and every picture here is the same.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                                SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    combiner.stages[0].konst_color = SL_KCSEL_1;
    combiner.stages[0].konst_alpha = SL_KCSEL_1;
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    combiner.alpha_test = 1;
    combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    combiner.alpha_ref[0] = 127;
    combiner.alpha_op = SL_AOP_AND;
    sl_material_desc material{};
    material.combiner = &combiner;
    const sl_material cutout = sl_material_create(&material);
    REQUIRE(cutout.id != 0);
    const sl_mesh left = quad(-1.0f, -1.0f, 0.0f, 1.0f);
    const sl_view_desc main = view({0.05f, 0.1f, 0.3f, 1.0f});
    // A port's loop, once.
    const auto pass = [&] {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_draw_desc d{};
        d.mesh = left;
        d.material = cutout;
        d.color = {1.0f, 1.0f, 1.0f, 1.0f};
        REQUIRE_EQ(sl_frame_draw(frame, sl_frame_view(frame, &main), &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    const auto made = [] {
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.pipelines_specialized;
    };
    const auto samples = [] {
        uint32_t got = 0;
        REQUIRE_EQ(sl_render_get_samples(&got), SL_OK);
        return got;
    };

    // At one sample a pixel the setting asks for nothing: on or off, the draw has the one pipeline.
    pass();
    pass();
    CHECK_EQ(samples(), 1u);
    const Pixels plain(window, width, height);
    CHECK_PIXEL(plain, 20, 36, 255, 255, 255, 255);
    CHECK_EQ(made(), 1u);
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    pass();
    CHECK_EQ(made(), 1u);
    CHECK(Pixels(window, width, height) == plain);
    REQUIRE_EQ(sl_settings_set_bool(setting, 1), SL_OK);
    pass();
    CHECK_EQ(made(), 1u);
    CHECK(Pixels(window, width, height) == plain);
    // While it follows the window the sink refuses the call.
    CHECK_EQ(sl_render_set_smooth_cutouts(0), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_smooth_cutouts(1), SL_ERROR_BUSY);

    // Multisampled, the cutout asks for a pipeline of its own, which covers samples; off, for the first again, made
    // once already; and on again for its own.
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.msaa"), "4x"), SL_OK);
    pass();
    pass();
    if (samples() == 1) {
        std::printf("  the device gives one sample a pixel: the multisampled half is skipped\n");
        return;
    }
    CHECK_EQ(made(), 2u);
    const Pixels sampled(window, width, height);
    CHECK_PIXEL(sampled, 20, 36, 255, 255, 255, 255);
    REQUIRE_EQ(sl_settings_set_bool(setting, 0), SL_OK);
    pass();
    pass();
    CHECK_EQ(made(), 2u);
    CHECK(Pixels(window, width, height) == sampled);
    REQUIRE_EQ(sl_settings_set_bool(setting, 1), SL_OK);
    pass();
    pass();
    CHECK_EQ(made(), 2u);
    CHECK(Pixels(window, width, height) == sampled);
}

TEST_CASE("gpu window: supersampling multiplies the window's scale and averages down") {
    Library lib;
    Library::start_render_at(160, 120);
    constexpr uint32_t width = 320, height = 240; // two window pixels a logical one
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const sl_setting supersampling = sl_settings_find("sonar.video.supersampling");
    const sl_setting render_scale = sl_settings_find("sonar.video.render_scale");
    REQUIRE(supersampling.id != 0);
    REQUIRE(render_scale.id != 0);
    // White from the left edge to a quarter of the way into logical column 80, on black.
    const Shape scene(quad(-1.0f, -1.0f, 80.25f / 80.0f - 1.0f, 1.0f), {1, 1, 1, 1}, {0, 0, 0, 1});
    const auto scale = [] {
        sl_target_layout layout{};
        REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
        return layout.scale;
    };
    // At a scale of 4 the logical column 80 is the target's 320 to 323 and the edge stands at 321. The window's pixel
    // 160 shows the columns 320 and 321, one white and one black, and its neighbours two of a kind.
    const auto check_average = [&] {
        const Pixels p(window, width, height);
        for (const uint32_t y : {0u, 120u, 239u}) {
            CHECK_PIXEL(p, 159, y, 255, 255, 255, 255);
            const Rgba half = p.at(160, y);
            CHECK(std::abs(half.r - 128) <= 2);
            CHECK_EQ(half.g, half.r);
            CHECK_EQ(half.b, half.r);
            CHECK_EQ(half.a, 255);
            CHECK_PIXEL(p, 161, y, 0, 0, 0, 255);
        }
    };

    // The factor off: the smallest scale that covers the window.
    scene.pass(window);
    CHECK_EQ(scale(), 2u);
    CHECK_TARGET(320, 240);

    // A factor of 2 is twice the window's rows, from the present after the frame that applied it.
    REQUIRE_EQ(sl_settings_set_int(supersampling, 2), SL_OK);
    CHECK_EQ(scale(), 2u);
    scene.pass(window);
    CHECK_EQ(scale(), 4u);
    CHECK_TARGET(640, 480);
    check_average();

    // The window decides, whatever the render scale says.
    REQUIRE_EQ(sl_settings_set_int(render_scale, 1), SL_OK);
    scene.pass(window);
    CHECK_EQ(scale(), 4u);
    CHECK_TARGET(640, 480);
    check_average();

    // Off again, the scale is the render scale's.
    REQUIRE_EQ(sl_settings_set_int(supersampling, 1), SL_OK);
    scene.pass(window);
    CHECK_EQ(scale(), 1u);
    CHECK_TARGET(160, 120);
}

// ---- The target at the window's box ---------------------------------------------------------------------------------

namespace {

// A row past twice the logical 640 x 480: the window's box is 1281 x 961 at its top-left, the scale 3.
constexpr uint32_t past_width = 1282, past_height = 961;

sl_target_layout target_layout() {
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    return layout;
}

// The display letterboxed in a window, as the window's present places it: the
// side that binds is the window's, the other rounded to the nearest pixel, halves up, and the box centered.
struct Box {
    uint32_t x, y, width, height;
};
Box box_of(uint32_t display, uint32_t height, uint32_t window_width, uint32_t window_height) {
    const uint64_t wide = uint64_t{window_width} * height, tall = uint64_t{window_height} * display;
    uint32_t w = window_width, h = window_height;
    if (wide > tall)
        w = static_cast<uint32_t>((tall + height / 2) / height);
    else if (tall > wide)
        h = static_cast<uint32_t>((wide + display / 2) / display);
    return {(window_width - w) / 2, (window_height - h) / 2, w, h};
}

// The window's pixels in the box at x, y are the main target's, byte for byte.
bool box_is_target(const Pixels& shown, uint32_t window_width, uint32_t x, uint32_t y) {
    const TargetSize s = target_size();
    const std::vector<uint8_t> target = target_pixels();
    for (uint32_t row = 0; row < s.height; ++row) {
        const uint8_t* t = target.data() + size_t{row} * s.width * 4;
        const uint8_t* p = shown.bytes().data() + (size_t{y + row} * window_width + x) * 4;
        if (!std::equal(t, t + size_t{s.width} * 4, p))
            return false;
    }
    return true;
}

// A flat red frame stretched across the display, and Layered's 2D layer over it: green over logical 40 to 120 a
// side, blue over the left half of that. What a window shows of it is the box and the layer's place alone, whatever
// the main target's size and draw scale.
class FlatLayered {
  public:
    FlatLayered() : left_(quad(-1.0f, -1.0f, 0.0f, 1.0f)), material_(opaque()) {}

    // Two passes of a port's loop, the first submit making the pipeline, and the window's pixels.
    Pixels shown(sl_window window, uint32_t width, uint32_t height) const {
        for (int i = 0; i < 2; ++i) {
            REQUIRE(sl_window_frame_begin(window) != 0);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            sl_view_desc main = view({1.0f, 0.0f, 0.0f, 1.0f});
            main.anchor = SL_ANCHOR_STRETCH;
            (void)sl_frame_view(frame, &main);
            sl_view_desc layer = view({0.0f, 1.0f, 0.0f, 1.0f}, SL_TARGET_LAYER);
            layer.viewport = {40.0f, 40.0f, 80.0f, 80.0f, 0.0f, 0.0f};
            draw(frame, sl_frame_view(frame, &layer), left_, material_, {0.0f, 0.0f, 1.0f, 1.0f});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        }
        return Pixels(window, width, height);
    }

  private:
    sl_mesh left_;
    sl_material material_;
};

} // namespace

TEST_CASE("gpu window: a followed window's target is its box, presented pixel for pixel") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(past_width, past_height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Middle scene;
    scene.pass(window);
    scene.pass(window);
    // The box, 1281 x 961, drawn whole at the scale 3's copies, at the ceiling of 32 sixteenths: 16 * 1281 / 640.
    CHECK_TARGET(1281, 961);
    const sl_target_layout layout = target_layout();
    CHECK_EQ(layout.target_width, 1281u);
    CHECK_EQ(layout.target_height, 961u);
    CHECK_EQ(layout.drawn_width, 1281u);
    CHECK_EQ(layout.drawn_height, 961u);
    CHECK_EQ(layout.scale, 3u);
    CHECK_EQ(layout.draw_scale, 32u);
    CHECK_EQ(draw_scale(), 32u);

    // At 1:1 the present copies the target into the box, whatever upscale is chosen: there is nothing to scale.
    CHECK(box_is_target(Pixels(window, past_width, past_height), past_width, 0, 0));
    const sl_setting upscale = sl_settings_find("sonar.video.upscale");
    REQUIRE(upscale.id != 0);
    for (const char* name : {"fsr1", "bicubic"}) {
        REQUIRE_EQ(sl_settings_set_text(upscale, name), SL_OK);
        scene.pass(window);
        CHECK(box_is_target(Pixels(window, past_width, past_height), past_width, 0, 0));
    }

    // The 2D layer stands where it does at the whole scale's 1920 x 1440, filtered into the same box: in window pixels
    // blue from column 80 and green from 160 to 240, rows 80 to 240, and the bar past the box's last column.
    REQUIRE_EQ(sl_settings_set_text(upscale, "bilinear"), SL_OK);
    const FlatLayered layered;
    const Pixels box = layered.shown(window, past_width, past_height);
    CHECK_PIXEL(box, 79, 160, 255, 0, 0, 255);
    CHECK_PIXEL(box, 82, 160, 0, 0, 255, 255);
    CHECK_PIXEL(box, 200, 160, 0, 255, 0, 255);
    CHECK_PIXEL(box, 242, 160, 255, 0, 0, 255);
    CHECK_PIXEL(box, 1280, 960, 255, 0, 0, 255);
    CHECK_PIXEL(box, 1281, 480, 0, 0, 0, 255);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.render_scale"), 3), SL_OK);
    const Pixels whole = layered.shown(window, past_width, past_height);
    CHECK_TARGET(1920, 1440);
    CHECK(whole == box);
}

TEST_CASE("gpu window: supersampling a followed window's box averages whole blocks of the target") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(past_width, past_height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.supersampling"), 2), SL_OK);
    const Shape scene(slopes(), {1.0f, 0.8f, 0.2f, 1.0f}, {0.05f, 0.1f, 0.3f, 1.0f});
    scene.pass(window);
    scene.pass(window);
    // Twice the box a side at the scale 5, where the whole scale's target would be 3200 x 2400.
    CHECK_TARGET(2562, 1922);
    const sl_target_layout layout = target_layout();
    CHECK_EQ(layout.scale, 5u);
    CHECK_EQ(layout.draw_scale, 64u);

    // Each of the box's pixels is the average of its 2 x 2 block of the target, worked here, to within 1.
    const Pixels shown(window, past_width, past_height);
    const std::vector<uint8_t> target = target_pixels();
    const auto texel = [&](uint32_t x, uint32_t y, uint32_t c) { return int{target[(size_t{y} * 2562 + x) * 4 + c]}; };
    uint64_t wrong = 0;
    for (uint32_t y = 0; y < 961; ++y)
        for (uint32_t x = 0; x < 1281; ++x) {
            const uint8_t* p = shown.bytes().data() + (size_t{y} * past_width + x) * 4;
            for (uint32_t c = 0; c < 4; ++c) {
                const int sum = texel(2 * x, 2 * y, c) + texel(2 * x + 1, 2 * y, c) + texel(2 * x, 2 * y + 1, c) +
                                texel(2 * x + 1, 2 * y + 1, c);
                if (std::abs(4 * int{p[c]} - sum) > 4) {
                    ++wrong;
                    break;
                }
            }
        }
    CHECK_EQ(wrong, uint64_t{0});
}

TEST_CASE("gpu window: copies at a followed window's box keep their size and read the drawn region alone") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(past_width, past_height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const CopyScene scene = copy_scene(); // its 16 x 16 copy target takes the frame's bottom-right corner
    const auto copy_target = [](uint32_t width, uint32_t height) {
        sl_texture_desc desc{};
        desc.width = width;
        desc.height = height;
        desc.format = SL_TEXTURE_RGBA8;
        desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture texture = sl_texture_create(&desc);
        REQUIRE(texture.id != 0);
        return texture;
    };
    const sl_texture whole = copy_target(640, 480), half = copy_target(320, 240);
    const Rgba flat{192, 64, 128, 255};
    const sl_vec4 color{192.0f / 255.0f, 64.0f / 255.0f, 128.0f / 255.0f, 1.0f};
    // A frame of the flat color, its view copied whole, at half size, and at its bottom-right 16 x 16, whose last row
    // and column are the drawn region's.
    const auto copy_flat = [&] {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc main = view(color);
        sl_copy_desc copy{};
        copy.view = sl_frame_view(frame, &main);
        copy.format = SL_COPY_RGBA8;
        copy.texture = whole;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        copy.texture = half;
        copy.flags = SL_COPY_FLAG_HALF;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        copy.texture = scene.copied;
        copy.flags = 0;
        copy.source = {624, 464, 16, 16};
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    };
    // A copy drawn back across the frame on black, point sampled, twice, the first submit making the pipeline: the
    // pixels of the drawn region that are not the flat color.
    const auto off_flat = [&](sl_texture texture) {
        for (int i = 0; i < 2; ++i) {
            REQUIRE(sl_window_frame_begin(window) != 0);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc main = view({0.0f, 0.0f, 0.0f, 1.0f});
            sl_texture_binding binding{};
            binding.texture = texture;
            binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
            sl_draw_desc desc{};
            desc.mesh = scene.whole;
            desc.material = scene.material;
            desc.color = {1.0f, 1.0f, 1.0f, 1.0f};
            desc.textures = &binding;
            desc.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, sl_frame_view(frame, &main), &desc), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        }
        const sl_target_layout layout = target_layout();
        const std::vector<uint8_t> pixels = target_pixels();
        uint64_t off = 0;
        for (uint32_t y = 0; y < layout.drawn_height; ++y)
            for (uint32_t x = 0; x < layout.drawn_width; ++x) {
                const uint8_t* p = pixels.data() + (size_t{y} * layout.target_width + x) * 4;
                off += !near({p[0], p[1], p[2], p[3]}, flat);
            }
        return off;
    };

    // At the ceiling the drawn region is the whole 1281 x 961 target; at 24 sixteenths it is the top-left 960 x 720,
    // with black past it, which a copy at its edge must not read.
    for (const uint32_t sixteenths : {0u, 24u}) {
        REQUIRE_EQ(sl_render_set_draw_scale(sixteenths), SL_OK);
        copy_flat();
        const sl_target_layout layout = target_layout();
        CHECK_TARGET(1281, 961);
        CHECK_EQ(layout.scale, 3u);
        CHECK_EQ(layout.drawn_width, sixteenths ? 960u : 1281u);
        CHECK_EQ(layout.drawn_height, sixteenths ? 720u : 961u);
        for (const sl_texture texture : {whole, half, scene.copied}) {
            copy_flat();
            CHECK_EQ(off_flat(texture), uint64_t{0});
        }
    }
    sl_texture_release(whole);
    sl_texture_release(half);
    sl_texture_release(scene.copied);
}

TEST_CASE("gpu window: a lowered sub-rectangle copy does not bleed pixels outside its source") {
    Library lib;
    Library::start_render_at(640, 480);
    // The player's widescreen window at 2x supersampling: 938 x 480 at 5x whole scale, drawn into 4232 x 2166.
    const sl_window window = virtual_window(2116, 1083);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.widescreen"), 1), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.supersampling"), 2), SL_OK);
    const CopyScene scene = copy_scene();
    sl_texture_desc target_desc{};
    target_desc.width = 256;
    target_desc.height = 256;
    target_desc.format = SL_TEXTURE_RGBA8;
    target_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture shadow = sl_texture_create(&target_desc);
    REQUIRE(shadow.id != 0);

    // A frame cleared opaque everywhere, then a centered 256 x 256 sub-view cleared transparent and copied as RA4
    // intensity, as a game's projected shadow map is. Sampling the copy back blended over green must leave every pixel
    // green, including the outer border where linear filtering would otherwise read the opaque pixels outside 256 x
    // 256.
    sl_material_desc blend_desc{};
    blend_desc.blend = SL_BLEND_ALPHA;
    blend_desc.flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    const sl_material alpha_mat = sl_material_create(&blend_desc);
    REQUIRE(alpha_mat.id != 0);

    for (int i = 0; i < 2; ++i) {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc clear_all = view({0.0f, 0.0f, 0.0f, 1.0f});
        clear_all.anchor = SL_ANCHOR_STRETCH;
        REQUIRE(sl_frame_view(frame, &clear_all).id != 0);

        sl_view_desc sub{};
        sub.target = SL_TARGET_MAIN;
        sub.camera.view = sl_mat34_identity();
        sub.camera.projection = sl_mat44_identity();
        sub.viewport = {0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 1.0f};
        sub.scissor = {0, 0, 256, 256};
        sub.anchor = SL_ANCHOR_CENTER;
        sub.flags = SL_VIEW_SHADOW_MAP | SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        sub.clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        sub.clear_depth = 1.0f;
        const sl_view sub_view = sl_frame_view(frame, &sub);
        REQUIRE(sub_view.id != 0);

        sl_copy_desc copy{};
        copy.view = sub_view;
        copy.source = {0, 0, 256, 256};
        copy.texture = shadow;
        copy.format = SL_COPY_RA4;
        copy.flags = SL_COPY_FLAG_INTENSITY | SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH;
        copy.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
        copy.clear_depth = 1.0f;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);

        sl_view_desc show = view({0.0f, 1.0f, 0.0f, 1.0f});
        show.anchor = SL_ANCHOR_STRETCH;
        const sl_view show_view = sl_frame_view(frame, &show);
        REQUIRE(show_view.id != 0);
        sl_texture_binding binding{};
        binding.texture = shadow;
        binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
        binding.sampler.wrap_u = binding.sampler.wrap_v = SL_WRAP_CLAMP;
        sl_draw_desc draw{};
        draw.mesh = scene.whole;
        draw.material = alpha_mat;
        draw.color = {1.0f, 1.0f, 1.0f, 1.0f};
        draw.textures = &binding;
        draw.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, show_view, &draw), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    }

    const sl_target_layout layout = target_layout();
    CHECK_EQ(layout.scale, 5u);
    CHECK_EQ(layout.drawn_width, 4232u);
    CHECK_EQ(layout.drawn_height, 2166u);
    const std::vector<uint8_t> pixels = target_pixels();
    uint64_t darkened = 0;
    for (uint32_t y = 0; y < layout.drawn_height; ++y)
        for (uint32_t x = 0; x < layout.drawn_width; ++x) {
            const uint8_t* p = pixels.data() + (size_t{y} * layout.target_width + x) * 4;
            darkened += (p[1] != 255);
        }
    CHECK_EQ(darkened, uint64_t{0});
    sl_material_release(alpha_mat);
    sl_texture_release(shadow);
    sl_texture_release(scene.copied);
}

TEST_CASE("gpu window: a multisampled lowered sub-rectangle copy does not bleed pixels outside its source") {
    Library lib;
    Library::start_render_at(640, 480);
    // Same widescreen + 2x supersampling layout with 4x MSAA: fractional sub-view edges must clear every subsample
    // and never resolve exterior alpha into the copied shadow map border.
    const sl_window window = virtual_window(2116, 1083);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.widescreen"), 1), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(sl_settings_find("sonar.video.supersampling"), 2), SL_OK);
    REQUIRE_EQ(sl_settings_set_text(sl_settings_find("sonar.video.msaa"), "4x"), SL_OK);
    const CopyScene scene = copy_scene();
    sl_texture_desc target_desc{};
    target_desc.width = 256;
    target_desc.height = 256;
    target_desc.format = SL_TEXTURE_RGBA8;
    target_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture shadow = sl_texture_create(&target_desc);
    REQUIRE(shadow.id != 0);

    sl_material_desc blend_desc{};
    blend_desc.blend = SL_BLEND_ALPHA;
    blend_desc.flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    const sl_material alpha_mat = sl_material_create(&blend_desc);
    REQUIRE(alpha_mat.id != 0);

    for (int i = 0; i < 2; ++i) {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc clear_all = view({0.0f, 0.0f, 0.0f, 1.0f});
        clear_all.anchor = SL_ANCHOR_STRETCH;
        REQUIRE(sl_frame_view(frame, &clear_all).id != 0);

        sl_view_desc sub{};
        sub.target = SL_TARGET_MAIN;
        sub.camera.view = sl_mat34_identity();
        sub.camera.projection = sl_mat44_identity();
        sub.viewport = {0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 1.0f};
        sub.scissor = {0, 0, 256, 256};
        sub.anchor = SL_ANCHOR_CENTER;
        sub.flags = SL_VIEW_SHADOW_MAP | SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        sub.clear_color = {0.0f, 0.0f, 0.0f, 0.0f};
        sub.clear_depth = 1.0f;
        const sl_view sub_view = sl_frame_view(frame, &sub);
        REQUIRE(sub_view.id != 0);

        sl_copy_desc copy{};
        copy.view = sub_view;
        copy.source = {0, 0, 256, 256};
        copy.texture = shadow;
        copy.format = SL_COPY_RA4;
        copy.flags = SL_COPY_FLAG_INTENSITY | SL_COPY_FLAG_CLEAR_COLOR | SL_COPY_FLAG_CLEAR_DEPTH;
        copy.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
        copy.clear_depth = 1.0f;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);

        sl_view_desc show = view({0.0f, 1.0f, 0.0f, 1.0f});
        show.anchor = SL_ANCHOR_STRETCH;
        const sl_view show_view = sl_frame_view(frame, &show);
        REQUIRE(show_view.id != 0);
        sl_texture_binding binding{};
        binding.texture = shadow;
        binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
        binding.sampler.wrap_u = binding.sampler.wrap_v = SL_WRAP_CLAMP;
        sl_draw_desc draw{};
        draw.mesh = scene.whole;
        draw.material = alpha_mat;
        draw.color = {1.0f, 1.0f, 1.0f, 1.0f};
        draw.textures = &binding;
        draw.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, show_view, &draw), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    }

    const sl_target_layout layout = target_layout();
    CHECK_EQ(layout.scale, 5u);
    CHECK_EQ(layout.drawn_width, 4232u);
    CHECK_EQ(layout.drawn_height, 2166u);
    const std::vector<uint8_t> pixels = target_pixels();
    uint64_t darkened = 0;
    for (uint32_t y = 0; y < layout.drawn_height; ++y)
        for (uint32_t x = 0; x < layout.drawn_width; ++x) {
            const uint8_t* p = pixels.data() + (size_t{y} * layout.target_width + x) * 4;
            darkened += (p[1] != 255);
        }
    CHECK_EQ(darkened, uint64_t{0});
    sl_material_release(alpha_mat);
    sl_texture_release(shadow);
    sl_texture_release(scene.copied);
}

TEST_CASE("gpu window: a fixed draw scale at a followed window's box keeps the box and the 2D layer") {
    Library lib;
    Library::start_render_at(640, 480);
    constexpr uint32_t width = 1920, height = 1080; // an 854-column display, its box 1920 x 1079 at the top
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const FlatLayered scene;
    const auto check_drawn = [](uint32_t sixteenths, uint32_t drawn_width, uint32_t drawn_height) {
        const sl_target_layout layout = target_layout();
        CHECK_EQ(layout.width + layout.added_columns, 854u);
        CHECK_EQ(layout.scale, 3u);
        CHECK_EQ(layout.target_width, 1920u);
        CHECK_EQ(layout.target_height, 1079u);
        CHECK_EQ(layout.draw_scale, sixteenths);
        CHECK_EQ(layout.drawn_width, drawn_width);
        CHECK_EQ(layout.drawn_height, drawn_height);
        CHECK_EQ(draw_scale(), sixteenths);
    };

    // 0 draws the whole target, at the ceiling of 35 sixteenths: 16 * 1079 / 480.
    const Pixels ceiling = scene.shown(window, width, height);
    CHECK_TARGET(1920, 1079);
    check_drawn(35, 1920, 1079);
    CHECK_PIXEL(ceiling, 960, 1078, 255, 0, 0, 255);
    CHECK_PIXEL(ceiling, 960, 1079, 0, 0, 0, 255);
    // 34 draws the top-left 1815 x 1020, shown in the same box with the layer in the same place.
    REQUIRE_EQ(sl_render_set_draw_scale(34), SL_OK);
    const Pixels lowered = scene.shown(window, width, height);
    check_drawn(34, 1815, 1020);
    CHECK(lowered == ceiling);
    // A draw scale past the ceiling is held to it.
    REQUIRE_EQ(sl_render_set_draw_scale(48), SL_OK);
    CHECK(scene.shown(window, width, height) == ceiling);
    check_drawn(35, 1920, 1079);
}

TEST_CASE("gpu window: the target follows a window resized between whole multiples") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(640, 480);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Middle scene;
    scene.pass(window);
    // Twenty sizes from 640 x 480 to 1919 x 1441, a few wider than the logical ratio and a few taller: each present
    // makes the target again at the window's box.
    uint32_t width = 0, height = 0;
    Box box{};
    for (uint32_t i = 0; i < 20; ++i) {
        width = 640 + 1279 * i / 19;
        height = 480 + 961 * i / 19;
        REQUIRE_EQ(sl_window_set_size(window, width, height), SL_OK);
        scene.pass(window);
        const sl_target_layout layout = target_layout();
        box = box_of(layout.width + layout.added_columns, layout.height, width, height);
        CHECK(target_size() == (TargetSize{box.width, box.height}));
        CHECK_EQ(layout.target_width, box.width);
        CHECK_EQ(layout.target_height, box.height);
    }
    CHECK_TARGET(1919, 1439);
    CHECK(box_is_target(Pixels(window, width, height), width, box.x, box.y));
}

TEST_CASE("gpu window: the goldens library holds a followed window's target at the whole scale") {
    Library lib;
    Library::start_render_at(640, 480);
    const sl_window window = virtual_window(past_width, past_height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Middle scene;
    scene.pass(window);
    CHECK_TARGET(1281, 961);
    // Open with no scenes, so no frame waits: the hold is on until it closes, and the target is the scale 3's.
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "hold";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "scenes.txt", std::ios::binary) << "# none\n";
    REQUIRE_EQ(sl_goldens_open((dir / "scenes.txt").string().c_str(), (dir / "out").string().c_str()), SL_OK);
    scene.pass(window);
    CHECK_TARGET(1920, 1440);
    const sl_target_layout layout = target_layout();
    CHECK_EQ(layout.scale, 3u);
    CHECK_EQ(layout.draw_scale, 48u);
    CHECK_EQ(layout.drawn_width, 1920u);
    CHECK_EQ(layout.drawn_height, 1440u);
    sl_goldens_close();
    scene.pass(window);
    CHECK_TARGET(1281, 961);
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
    render_red();
    REQUIRE_EQ(sl_ui_frame(&ui), SL_OK); // shown: the sheet from its first frame
    present(window);
    const Pixels shown(window, width, height);
    CHECK(!(shown == hidden));
}

TEST_CASE("gpu window: the overlay's effects blur and darken the image, and off leave it beside the sheet") {
    Library lib;
    Library::start_render();
    constexpr uint32_t width = 640, height = 480;
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);
    sl_ui_frame_desc ui{};
    ui.width = width;
    ui.height = height;
    ui.window = window;
    ui.delta_seconds = 1.0f; // each frame ends the sheet's motion sooner
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            render_red();
            REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
            present(window);
        }
    };
    frames(1);
    const Pixels hidden(window, width, height);

    REQUIRE_EQ(sl_ui_show(), SL_OK);
    frames(4);
    const Pixels on(window, width, height);
    sonar::ui::ElementView sheet{};
    REQUIRE(sonar::ui_find_element("sheet", sheet));
    REQUIRE(sheet.width > 0);
    // Above the sheet, halfway to the window's edge: the image, darkened by the scrim and the sheet's shadow.
    const uint32_t bx = width / 2, by = static_cast<uint32_t>(sheet.y / 2);
    REQUIRE(by > 0);
    CHECK_PIXEL(hidden, bx, by, 255, 0, 0, 255);
    CHECK(on.at(bx, by).r < 220);
    CHECK(on.at(bx, by).r > on.at(bx, by).g);
    // The sheet's whole box: more of the red comes through the glass than through the flat sheet.
    const auto red_in_sheet = [&](const Pixels& p) {
        uint64_t sum = 0;
        for (uint32_t y = static_cast<uint32_t>(sheet.y); y < static_cast<uint32_t>(sheet.y + sheet.height); ++y)
            for (uint32_t x = static_cast<uint32_t>(sheet.x); x < static_cast<uint32_t>(sheet.x + sheet.width); ++x)
                sum += p.at(x, y).r;
        return sum;
    };

    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.ui.effects"), 0), SL_OK);
    frames(4); // applied at the first present, flat at the next frame
    const Pixels off(window, width, height);
    CHECK(!(off == on));
    CHECK_PIXEL(off, bx, by, 255, 0, 0, 255); // flat: nothing beside the sheet
    CHECK(red_in_sheet(on) > red_in_sheet(off));
    CHECK_EQ(sonar::ui_draw_data().reads_base, false);

    // On again, as it was, once the sheet has opened anew.
    REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.ui.effects"), 1), SL_OK);
    frames(6);
    CHECK(Pixels(window, width, height) == on);
}

TEST_CASE("gpu window: picture settings menu renders every organized section cleanly") {
    Library lib;
    Library::start_render();
    constexpr uint32_t width = 1280, height = 720;
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    sl_ui_frame_desc ui{};
    ui.width = width;
    ui.height = height;
    ui.window = window;
    ui.delta_seconds = 1.0f;
    const auto pump = [&](int count) {
        for (int i = 0; i < count; ++i) {
            render_red();
            REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
            present(window);
        }
    };
    pump(6);
    sonar::ui::ElementView sheet{};
    REQUIRE(sonar::ui_find_element("sheet", sheet));
    CHECK(sheet.width > 400.0f);
    CHECK(sheet.height > 300.0f);
    // Navigate down through the Picture page so the lower sections (Lighting, Shadows & reflections, Textures &
    // distance, Compatibility) scroll cleanly into view.
    for (int i = 0; i < 16; ++i) {
        sl_ui_event ev{};
        ev.type = SL_UI_EVENT_KEY;
        ev.code = 0x51; // USB HID Down Arrow
        ev.down = 1;
        (void)sl_ui_handle_event(&ev);
        pump(2);
    }
    sonar::ui::ElementView after{};
    REQUIRE(sonar::ui_find_element("sheet", after));
    CHECK(after.width > 400.0f);
}

TEST_CASE("gpu window: the HUD draws over the image in its corner, and the sink times presents while it shows") {
    Library lib;
    Library::start_render();
    constexpr uint32_t width = 640, height = 480;
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);
    const sl_setting hud = sl_settings_find("sonar.ui.hud");
    REQUIRE(hud.id != 0);
    sl_ui_frame_desc ui{};
    ui.width = width;
    ui.height = height;
    ui.window = window;
    ui.delta_seconds = 0.1f;
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) {
            render_red();
            REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
            present(window);
        }
    };
    const auto stats = [] {
        sl_render_stats st{};
        sl_render_get_stats(&st);
        return st;
    };
    const auto same = [](Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
    frames(2);
    const Pixels image(window, width, height);
    CHECK(!sonar::render_gpu_time_wanted());
    CHECK_EQ(stats().presents_timed, uint64_t{0});

    REQUIRE_EQ(sl_settings_set_bool(hud, 1), SL_OK);
    frames(8); // applied at the first present, shown from the next frame
    CHECK(sonar::render_gpu_time_wanted());
    sonar::ui::ElementView box{};
    REQUIRE(sonar::ui_find_element("hud", box));
    REQUIRE(box.width > 0);
    REQUIRE(box.height > 0);
    CHECK(box.x > width / 2.0f); // the top right corner
    CHECK(box.y < height / 4.0f);
    const Pixels shown(window, width, height);
    // Inside its box the image is covered; outside it and its shadow, every pixel is the image's.
    const uint32_t x0 = static_cast<uint32_t>(box.x), y0 = static_cast<uint32_t>(box.y);
    const uint32_t x1 = static_cast<uint32_t>(box.x + box.width), y1 = static_cast<uint32_t>(box.y + box.height);
    CHECK(!same(shown.at((x0 + x1) / 2, (y0 + y1) / 2), image.at((x0 + x1) / 2, (y0 + y1) / 2)));
    constexpr uint32_t margin = 24; // its shadow
    uint64_t differ = 0;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const bool by_it = x + margin >= x0 && x <= x1 + margin && y + margin >= y0 && y <= y1 + margin;
            if (!by_it && !same(shown.at(x, y), image.at(x, y)))
                ++differ;
        }
    CHECK_EQ(differ, uint64_t{0});
    // The sink's clock runs for it.
    const sl_render_stats on = stats();
    CHECK(on.presents_timed > 0u);
    CHECK(on.gpu_present_ns > 0u);
    CHECK(sonar::render_gpu_frame_ns() > 0u);

    // Off: the image again, and the clock stops; the present after the one that stops it takes its last report.
    REQUIRE_EQ(sl_settings_set_bool(hud, 0), SL_OK);
    frames(2);
    CHECK(!sonar::render_gpu_time_wanted());
    CHECK(Pixels(window, width, height) == image);
    frames(1);
    const uint64_t timed = stats().presents_timed;
    frames(3);
    CHECK_EQ(stats().presents_timed, timed);
    CHECK_EQ(sonar::render_gpu_frame_ns(), uint64_t{0});
}
#endif

namespace {

// The frame of the cases of a pass drawn straight into the window's image, at a logical 64 x 48: a first view
// clearing color and depth over the whole frame, or over its left half alone, then a quad in front of the clear's
// depth and one behind it, which shows only where the clear's depth is wrong.
constexpr uint32_t passes_width = 64, passes_height = 48;

class Passes {
  public:
    Passes()
        : front_(quad(-0.75f, -0.75f, 0.25f, 0.25f, 0.1f)), behind_(quad(-0.25f, -0.25f, 0.75f, 0.75f, 0.9f)),
          material_(opaque()) {}

    void submit(bool half = false) const {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc main = view({0.25f, 0.5f, 0.75f, 1.0f});
        main.flags |= SL_VIEW_CLEAR_DEPTH;
        main.clear_depth = 0.6f;
        if (half)
            main.viewport = {0.0f, 0.0f, passes_width / 2.0f, static_cast<float>(passes_height), 0.0f, 1.0f};
        const sl_view v = sl_frame_view(frame, &main);
        draw(frame, v, front_, material_, {1.0f, 1.0f, 0.0f, 1.0f});
        draw(frame, v, behind_, material_, {1.0f, 0.0f, 1.0f, 1.0f});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }

    // One pass of a port's loop.
    void pass(sl_window window, bool half = false) const {
        REQUIRE(sl_window_frame_begin(window) != 0);
        submit(half);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    }

  private:
    sl_mesh front_, behind_;
    sl_material material_;
};

// A pass with the present's passes switched on or off, and the window's pixels and the main target's after it.
struct Shown {
    std::vector<uint8_t> window, target;
    bool operator==(const Shown&) const = default;
};
Shown shown(const Passes& scene, sl_window window, uint32_t width, uint32_t height, bool on, bool half = false) {
    sonar::render::set_pass_switches(on, on);
    scene.pass(window, half);
    return {Pixels(window, width, height).bytes(), target_pixels()};
}

// What pass_counts gained since `before`.
sonar::render::PassCounts counted_since(const sonar::render::PassCounts& before) {
    sonar::render::PassCounts now = sonar::render::pass_counts();
    now.straight -= before.straight;
    now.load_clears -= before.load_clears;
    return now;
}

} // namespace

TEST_CASE("gpu window: a present's pass drawn straight into the bound window's image is the pass through the target") {
    struct Case {
        uint32_t width, height;
        bool widescreen, straight;
    };
    // The target's size, a row taller and a column wider than the target, where the pass draws straight with a depth
    // of the image's size and its bars cleared black, and bars on the left, where it draws through the target.
    for (const Case c : {Case{128, 96, true, true}, Case{128, 97, true, true}, Case{129, 96, true, true},
                         Case{132, 96, false, false}}) {
        Library lib;
        Library::start_render_at(passes_width, passes_height);
        const sl_window window = virtual_window(c.width, c.height);
        REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
        REQUIRE_EQ(sl_settings_set_bool(sl_settings_find("sonar.video.widescreen"), c.widescreen), SL_OK);
        const Passes scene;
        scene.pass(window); // the pipelines
        scene.pass(window);
        CHECK_TARGET(128, 96);
        const Shown through = shown(scene, window, c.width, c.height, false);
        const sonar::render::PassCounts before = sonar::render::pass_counts();
        const Shown straight = shown(scene, window, c.width, c.height, true);
        const sonar::render::PassCounts added = counted_since(before);
        CHECK(straight == through);
        CHECK_EQ(added.straight, c.straight ? 1u : 0u);
        // The clear as the load op, and again where the target is read after a pass drawn straight, which draws the
        // pass into it.
        CHECK_EQ(added.load_clears, c.straight ? 2u : 1u);
        // The target in the window's format, B8G8R8A8 on the desktop's GPUs and lavapipe, read back as RGBA.
        CHECK(added.bgra);
        const uint32_t left = c.straight ? 0 : (c.width - 128) / 2; // straight at the top left, otherwise centered
        const Pixels p(window, c.width, c.height);
        CHECK_PIXEL(p, left + 96, 24, 64, 128, 191, 255); // the clear, the quad behind it hidden
        CHECK_PIXEL(p, left + 32, 72, 255, 255, 0, 255);  // the quad in front
        CHECK_PIXEL(p, left + 127, 95, 64, 128, 191, 255);
        if (c.width > 128)
            CHECK_PIXEL(p, c.straight ? 128 : 0, 48, 0, 0, 0, 255);
        if (c.height > 96)
            CHECK_PIXEL(p, 64, 96, 0, 0, 0, 255);
        const std::vector<uint8_t>& t = straight.target;
        CHECK_EQ(int{t[(24 * 128 + 96) * 4]}, 64);
        CHECK_EQ(int{t[(24 * 128 + 96) * 4 + 2]}, 191);

        // A first view over the left half alone: its clear is drawn.
        const Shown half_through = shown(scene, window, c.width, c.height, false, true);
        const sonar::render::PassCounts half_before = sonar::render::pass_counts();
        CHECK(shown(scene, window, c.width, c.height, true, true) == half_through);
        CHECK_EQ(counted_since(half_before).load_clears, 0u);
        sonar::render::set_pass_switches(true, true);
    }
}

TEST_CASE("gpu window: the main target read or waited for between a present and the window's present") {
    Library lib;
    Library::start_render_at(passes_width, passes_height);
    constexpr uint32_t width = 128, height = 97;
    const sl_window window = virtual_window(width, height);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Passes scene;
    scene.pass(window);
    scene.pass(window);
    // The target between the presents, then after both, and the window's pixels: the present is drawn into the
    // target at the read or the wait, and the window shows it.
    const auto run = [&](bool on, bool read) {
        sonar::render::set_pass_switches(on, on);
        REQUIRE(sl_window_frame_begin(window) != 0);
        scene.submit();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        std::vector<uint8_t> between;
        uint64_t gpu_ns = 0;
        if (read)
            between = target_pixels();
        else
            REQUIRE_EQ(sl_render_wait_gpu(&gpu_ns), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        return std::array<std::vector<uint8_t>, 3>{between, target_pixels(), Pixels(window, width, height).bytes()};
    };
    for (const bool read : {true, false}) {
        const auto through = run(false, read);
        const sonar::render::PassCounts before = sonar::render::pass_counts();
        const auto straight = run(true, read);
        CHECK(straight == through);
        CHECK_EQ(counted_since(before).straight, 0u);
        if (read)
            CHECK(straight[0] == straight[1]);
    }
    sonar::render::set_pass_switches(true, true);
}

TEST_CASE("gpu window: a latch draws a pass drawn straight again only when it lets go of the pass's frames") {
    Library lib;
    Library::start_render_at(passes_width, passes_height);
    const sl_window window = virtual_window(128, 96);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    const Passes scene;
    scene.pass(window); // the pipelines
    sonar::render::set_pass_switches(false, false);
    scene.pass(window);
    const std::vector<uint8_t> through = target_pixels();
    sonar::render::set_pass_switches(true, true);
    uint64_t sim_ns = 0;
    // A present since the last submit: the latch keeps the pair it showed and draws nothing, and the target read
    // after it is the pass, drawn again then from the frames still held.
    sonar::render::PassCounts before = sonar::render::pass_counts();
    scene.pass(window);
    CHECK_EQ(counted_since(before).straight, 1u);
    before = sonar::render::pass_counts();
    sonar::render_tick_boundary(sim_ns += 16'000'000, true);
    CHECK_EQ(counted_since(before).load_clears, 0u);
    CHECK(target_pixels() == through);
    CHECK_EQ(counted_since(before).load_clears, 1u);
    // A submit since the last present: the latch moves the pair past the frames the pass drew, so it draws the pass
    // again first, and the read after it draws nothing.
    scene.pass(window);
    scene.submit();
    before = sonar::render::pass_counts();
    sonar::render_tick_boundary(sim_ns += 16'000'000, true);
    CHECK_EQ(counted_since(before).load_clears, 1u);
    CHECK(target_pixels() == through);
    CHECK_EQ(counted_since(before).load_clears, 1u);
    scene.pass(window);
}

TEST_CASE("gpu window: a second window shows the main target a pass drawn straight left unwritten") {
    Library lib;
    Library::start_render_at(passes_width, passes_height);
    const sl_window bound = virtual_window(128, 96);
    const sl_window other = virtual_window(100, 60);
    REQUIRE_EQ(sl_window_settings_bind(bound), SL_OK);
    const Passes scene;
    // Both windows' pixels after a pass, the bound window presenting first or last.
    const auto run = [&](bool on, bool bound_first) {
        sonar::render::set_pass_switches(on, on);
        REQUIRE(sl_window_frame_begin(bound) != 0);
        REQUIRE(sl_window_frame_begin(other) != 0);
        scene.submit();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        for (const sl_window w : bound_first ? std::array{bound, other} : std::array{other, bound})
            REQUIRE_EQ(sl_window_present(w, 1.0f), SL_OK);
        return std::array<std::vector<uint8_t>, 3>{Pixels(bound, 128, 96).bytes(), Pixels(other, 100, 60).bytes(),
                                                   target_pixels()};
    };
    (void)run(false, true); // the pipelines
    (void)run(false, true);
    for (const bool bound_first : {true, false}) {
        const auto through = run(false, bound_first);
        const sonar::render::PassCounts before = sonar::render::pass_counts();
        const auto straight = run(true, bound_first);
        CHECK(straight == through);
        // The window that presents first draws the present: straight when it is the bound one.
        CHECK_EQ(counted_since(before).straight, bound_first ? 1u : 0u);
    }
    sonar::render::set_pass_switches(true, true);
}

TEST_CASE("gpu window: a frame drawn unpresented between a present and the window's present") {
    // The window's pixels and the target's after a frame of CopyScene's is drawn unpresented between the presents,
    // in a library of its own each time, so the copy target starts the same.
    const auto run = [](bool on) {
        Library lib;
        Library::start_render_at(size, size);
        const sl_window window = virtual_window(2 * size, 2 * size);
        REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
        sonar::render::set_pass_switches(on, on);
        const CopyScene scene = copy_scene();
        for (int i = 0; i < 3; ++i) {
            REQUIRE(sl_window_frame_begin(window) != 0);
            REQUIRE_EQ(submit_copied(scene), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        }
        sl_render_stats stats;
        sl_render_get_stats(&stats);
        const uint64_t unpresented = stats.frames_drawn_unpresented;
        const sonar::render::PassCounts before = sonar::render::pass_counts();
        REQUIRE(sl_window_frame_begin(window) != 0);
        REQUIRE_EQ(submit_copied(scene), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        // X(1) and X(2) replace frames without copies; X(3) replaces X(1), whose copies no present ran.
        for (uint32_t k = 1; k <= 3; ++k)
            REQUIRE_EQ(submit_copying(scene, k), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.frames_drawn_unpresented - unpresented, 1u);
        CHECK_EQ(counted_since(before).straight, 0u);
        sonar::render::set_pass_switches(true, true);
        return std::array<std::vector<uint8_t>, 2>{Pixels(window, 2 * size, 2 * size).bytes(), target_pixels()};
    };
    const auto through = run(false);
    CHECK(run(true) == through);
}

TEST_CASE("gpu window: live backend switch preserves meshes, textures, overlay and pixels without reboot") {
    Library lib;
    Library::start_render_at(size, size);
    const sl_window window = virtual_window(32, 32);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);

    const sl_setting backend_setting = sl_settings_find("sonar.video.backend");
    REQUIRE(backend_setting.id != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(backend_setting, &info), SL_OK);
    uint32_t auto_idx = UINT32_MAX, gl_idx = UINT32_MAX;
    for (uint32_t i = 0; i < info.choice_count; ++i) {
        const char* name = sl_settings_get_choice_name(backend_setting, i);
        if (name && std::strcmp(name, "auto") == 0)
            auto_idx = i;
        else if (name && std::strcmp(name, "opengl") == 0)
            gl_idx = i;
    }
    REQUIRE(auto_idx != UINT32_MAX);
    REQUIRE(gl_idx != UINT32_MAX);

    // Textured quad with a static RGBA8 texture and a dynamic texture updated live.
    static const sl_vertex_attribute attrs[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const float verts[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                           -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc md{};
    md.vertex_count = 6;
    md.vertex_stride = 20;
    md.attributes = attrs;
    md.attribute_count = 2;
    md.vertices = verts;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);

    const uint8_t init_tex[4 * 4] = {
        220, 40, 40,  255, 40,  220, 40, 255, // top row: red, green
        40,  40, 220, 255, 220, 220, 40, 255, // bottom row: blue, yellow
    };
    sl_texture_desc td{};
    td.width = 2;
    td.height = 2;
    td.format = SL_TEXTURE_RGBA8;
    td.flags = SL_TEXTURE_DYNAMIC;
    td.data = init_tex;
    const sl_texture tex = sl_texture_create(&td);
    REQUIRE(tex.id != 0);
    const sl_material mat = opaque();

    const auto draw_and_present = [&]() {
        REQUIRE(sl_window_frame_begin(window) != 0);
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        const sl_view_desc vdesc = view({0.0f, 0.0f, 0.0f, 1.0f});
        const sl_view v = sl_frame_view(f, &vdesc);
        sl_texture_binding tb{};
        tb.texture = tex;
        tb.sampler.min_filter = tb.sampler.mag_filter = SL_FILTER_NEAREST;
        sl_draw_desc dd{};
        dd.mesh = mesh;
        dd.material = mat;
        dd.color = {1.0f, 1.0f, 1.0f, 1.0f};
        dd.textures = &tb;
        dd.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(f, v, &dd), SL_OK);
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
        return Pixels(window, 32, 32);
    };

    const std::string initial_driver = sonar::render_active_driver();
    REQUIRE(!initial_driver.empty());
    const Pixels initial_px = draw_and_present();
    CHECK_EQ(initial_px.at(4, 4).r, 220);
    CHECK_EQ(initial_px.at(28, 4).g, 220);
    CHECK_EQ(initial_px.at(4, 28).b, 220);

    // Switch live to OpenGL via the in-game setting (applies on next sl_window_frame_begin).
    REQUIRE_EQ(sl_settings_set_choice(backend_setting, gl_idx), SL_OK);
    const Pixels gl_px = draw_and_present();
    const std::string gl_driver = sonar::render_active_driver();
    CHECK(gl_driver == "opengl" || gl_driver == "opengles");
    CHECK(gl_px == initial_px);

    // Update dynamic texture while running on OpenGL, verify it shows, then switch back to Auto.
    const uint8_t updated_tex[4 * 4] = {
        40,  220, 220, 255, 220, 40,  220, 255, // cyan, magenta
        220, 140, 40,  255, 240, 240, 240, 255, // orange, white
    };
    REQUIRE_EQ(sl_texture_update(tex, updated_tex), SL_OK);
    const Pixels gl_updated = draw_and_present();
    CHECK_EQ(gl_updated.at(4, 4).g, 220);
    CHECK_EQ(gl_updated.at(4, 4).b, 220);
    CHECK(!(gl_updated == gl_px));

    // Switch live back to Auto (native backend) and verify updated texture & pixels survive intact.
    REQUIRE_EQ(sl_settings_set_choice(backend_setting, auto_idx), SL_OK);
    const Pixels back_px = draw_and_present();
    CHECK(back_px == gl_updated);

    // A failed live switch leaves the active backend and pixels completely intact.
    CHECK(sonar::render_switch_backend(SL_GPU_BACKEND_SDLGPU, "nonexistent_driver") != SL_OK);
    const Pixels after_fail = draw_and_present();
    CHECK(after_fail == back_px);

#if SONAR_TEST_UI
    // Also verify switching while the in-game overlay menu is visible (RmlUi texture/bake migration).
    REQUIRE_EQ(sl_ui_init(nullptr), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    sl_ui_frame_desc ui{};
    ui.width = 32;
    ui.height = 32;
    ui.window = window;
    ui.delta_seconds = 0.5f;
    REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    REQUIRE_EQ(sl_settings_set_choice(backend_setting, gl_idx), SL_OK);
    REQUIRE(sl_window_frame_begin(window) != 0);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    REQUIRE_EQ(sl_ui_frame(&ui), SL_OK);
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    const Pixels ui_on_gl(window, 32, 32);
    CHECK(!(ui_on_gl == after_fail));
#endif
}

TEST_CASE("gpu window: startup auto-falls back when a saved backend driver is unavailable") {
    Library lib;
    // Simulate a saved config naming a driver unavailable on this platform (e.g., Metal on Linux, Vulkan on a PC
    // without Vulkan drivers): sl_render_init must fall back cleanly instead of failing to open.
#if defined(__APPLE__)
    REQUIRE_EQ(sl_settings_override("sonar.video.backend=direct3d12"), SL_OK);
#else
    REQUIRE_EQ(sl_settings_override("sonar.video.backend=metal"), SL_OK);
#endif
    Library::start_render_at(size, size);
    const sl_window window = virtual_window(32, 32);
    REQUIRE_EQ(sl_window_settings_bind(window), SL_OK);
    CHECK(sonar::render_active_driver()[0] != '\0');
    REQUIRE(sl_window_frame_begin(window) != 0);
    render_red();
    REQUIRE_EQ(sl_window_present(window, 1.0f), SL_OK);
    const Pixels px(window, 32, 32);
    CHECK_PIXEL(px, 16, 16, 255, 0, 0, 255);
}
