// Virtual windows (window.h, SL_WINDOW_VIRTUAL) presenting the GPU sink's main target, headless: no platform
// window opens. A 16 x 16 target letterboxed into windows of other shapes, windows made before and after the
// sink, the 2D layer (SL_TARGET_LAYER) drawn over it at the window's resolution and placed by its anchors, the post
// chain's upscales and sharpening (sl_render_set_post), and the overlay drawn over the letterboxed frame. Needs a GPU.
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

#include <array>
#include <cstddef>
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
            REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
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

    // Presenting the target again draws nothing, its view having no draws; a window present draws the layer's one
    // draw, with a vertex and a fragment push.
    DrawCounts before = draw_counts();
    REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
    CHECK(added_since(before) == (DrawCounts{0, 0, 0, 0, 0, 0, 0}));
    before = draw_counts();
    present(window);
    CHECK(added_since(before) == (DrawCounts{1, 1, 1, 1, 0, 0, 2}));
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
    REQUIRE_EQ(sl_render_read_pixels(target, 0), SL_OK);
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
    REQUIRE_EQ(sl_render_read_pixels(target, 0), SL_OK);
    CHECK_EQ(target[(size_t{9} * size + 9) * 4], 0);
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
