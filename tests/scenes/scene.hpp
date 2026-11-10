// Synthetic scenes (validation.md, Synthetic scenes): each scene draws one targeted case through the C API into the
// GPU sink's main target, which is read back and compared with the scene's golden, tests/scenes/goldens/<name>.png.
//
// A scene shown in a window (SCENE_SHOWN) is compared by what the window showed of it instead: the main target through
// the post chain the window's settings choose, at the window's resolution.
//
// The backend comes from SONAR_SCENE_BACKEND: sdlgpu (the default) or gl, which is not built yet. A scene that
// differs writes what it drew and a picture of the difference below the build's scenes/<backend>/ directory.
// SONAR_SCENES_UPDATE=1 writes the goldens instead; a new or changed golden is reviewed by eye before it is committed.
#pragma once

#include <sonar/base/math.hpp>
#include <sonar/render.h>

#include "sl_test.hpp"

#include <cstdint>
#include <initializer_list>

namespace sonar::scenes {

// Every scene's main target: 4:3, small enough that goldens stay small, large enough to show edges.
constexpr uint32_t width = 160, height = 120;

// How far a scene may stray from its golden: the share of pixels allowed to differ by more than `channel` in any
// channel. Interiors are exact across GPUs within rounding; lines, points and gradients get room.
struct Tolerance {
    int channel = 2;
    double share = 0.0;
};

// Starts sonarlib with the GPU sink at the render scale, calls draw, which must present at least once, and compares
// the main target, scale times the logical size a side, with the golden. The sink draws with specialized shaders, each
// made before its frame is drawn (sl_render_set_specialized_shaders, sl_render_set_shader_wait). A scene that made one
// is then drawn again in a library that draws with the general shader, and the two pictures must be the same byte for
// byte: draw is called twice, each time in a library of its own.
void run(const char* name, Tolerance tolerance, void (*draw)(), uint32_t scale = 1);

// Starts sonarlib with the window system, as gpu_window does, and the GPU sink, overrides each "key=value" of
// `settings` (sl_settings_override), and makes a virtual window of the size given, bound to the video settings. It
// begins the window's frame, calls draw, presents the window and compares what it showed with the golden. Nothing
// opens on the desktop: a virtual window has no platform window.
void run_shown(const char* name, Tolerance tolerance, void (*draw)(), uint32_t window_width, uint32_t window_height,
               std::initializer_list<const char*> settings);

// run_shown with sonar.video.msaa at `count`, 2, 4 or 8, beside the settings. The golden is the one of the count the
// sink made, which sl_render_get_samples gives after the present: <scene>_msaa<made>.png, or at one sample
// <scene>_<one>.png, the golden of the same settings without the count. A GPU without a count so proves the count
// below it, and the case never skips. Updating, it writes a golden only where the count made is the count asked for.
void run_sampled(const char* scene, const char* one, uint32_t count, Tolerance tolerance, void (*draw)(),
                 uint32_t window_width, uint32_t window_height, std::initializer_list<const char*> settings);

// ---- Drawing helpers ----------------------------------------------------------------------------------------

struct Vertex {
    float x, y, z;
    float r, g, b, a;
};

// A mesh of position and color vertices, unindexed or with 16- or 32-bit indices.
sl_mesh mesh(const Vertex* vertices, uint32_t vertex_count, const void* indices, uint32_t index_count,
             sl_index_format format, sl_primitive primitive = SL_PRIMITIVE_TRIANGLES);
sl_mesh mesh(std::initializer_list<Vertex> vertices, sl_primitive primitive = SL_PRIMITIVE_TRIANGLES);
sl_mesh mesh(std::initializer_list<Vertex> vertices, std::initializer_list<uint16_t> indices,
             sl_primitive primitive = SL_PRIMITIVE_TRIANGLES);
sl_mesh mesh32(std::initializer_list<Vertex> vertices, std::initializer_list<uint32_t> indices,
               sl_primitive primitive = SL_PRIMITIVE_TRIANGLES);
// A rectangle at depth z in one color, wound counter-clockwise.
sl_mesh rect(float x0, float y0, float x1, float y1, float z, sl_vec4 color = {1, 1, 1, 1});

sl_material material(sl_blend blend = SL_BLEND_OPAQUE, sl_cull cull = SL_CULL_BACK, uint32_t flags = 0,
                     float alpha_cutoff = 0.0f);

// A texture of one or more levels, tightly packed as sl_texture_desc lays them out.
sl_texture texture(uint32_t w, uint32_t h, sl_texture_format format, const void* data, uint32_t mips = 1);

// A view of the whole target that clears color and depth; with the identity camera, positions are clip space.
sl_view_desc view(sl_vec4 clear = {0, 0, 0, 1});

// A right-handed perspective projection looking down -z, depth 0 at near and 1 at far.
Mat44 perspective(float fov_y_radians, float aspect, float near_z, float far_z);

struct Draw {
    sl_mesh mesh;
    sl_material material;
    sl_vec4 color = {1, 1, 1, 1};
    sl_xform xform = {0};
    sl_range range = {0, 0};
    sl_texture_binding texture = {}; // bound as texture 0 when its handle is not zero
};

void draw(sl_frame* frame, sl_view view, const Draw& d);

// Records one frame, submits it and presents it at alpha 1. record adds the views and draws.
template <class F>
void frame(F&& record) {
    sl_frame* f = sl_frame_begin();
    REQUIRE(f != nullptr);
    record(f);
    REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f, nullptr), SL_OK);
}

} // namespace sonar::scenes

// Defines a scene: SCENE(name, tolerance...) { draw }, run as the test case "scene <name>".
#define SCENE(name, ...)                                                                                               \
    static void sl_scene_##name();                                                                                     \
    TEST_CASE("scene " #name) {                                                                                        \
        ::sonar::scenes::run(#name, ::sonar::scenes::Tolerance{__VA_ARGS__}, &sl_scene_##name);                        \
    }                                                                                                                  \
    static void sl_scene_##name()

// Runs scene `name` again at a render scale, as the test case "scene <name> x<scale>", against the golden
// <name>_x<scale>.png. It follows the scene's SCENE in the same file.
#define SCENE_SCALED(name, scale, ...)                                                                                 \
    TEST_CASE("scene " #name " x" #scale) {                                                                            \
        ::sonar::scenes::run(#name "_x" #scale, ::sonar::scenes::Tolerance{__VA_ARGS__}, &sl_scene_##name, scale);     \
    }

// Shows scene `name` in a virtual window of window_width x window_height pixels under the settings given, each a
// "key=value" string, as the test case "scene <name> <mode>", against the golden <name>_<mode>.png: what the window
// showed, at the tolerance a scene has when it gives none. It follows the scene's draw, static void sl_scene_<name>(),
// in the same file.
#define SCENE_SHOWN(name, mode, window_width, window_height, ...)                                                      \
    TEST_CASE("scene " #name " " #mode) {                                                                              \
        ::sonar::scenes::run_shown(#name "_" #mode, ::sonar::scenes::Tolerance{}, &sl_scene_##name, window_width,      \
                                   window_height, {__VA_ARGS__});                                                      \
    }

// Shows scene `name` as SCENE_SHOWN does, with sonar.video.msaa at `count` beside the settings given, as the test
// case "scene <name> msaa<count>", against the golden of the count the GPU made: <name>_msaa<made>.png, or at one
// sample <name>_<one>.png, where `one` is the SCENE_SHOWN mode of the same settings (run_sampled).
#define SCENE_SAMPLED(name, one, count, window_width, window_height, ...)                                              \
    TEST_CASE("scene " #name " msaa" #count) {                                                                         \
        ::sonar::scenes::run_sampled(#name, #one, count, ::sonar::scenes::Tolerance{}, &sl_scene_##name, window_width, \
                                     window_height, {__VA_ARGS__});                                                    \
    }
