# Getting started

This page builds sonarlib, runs its first example and walks through that program. Read it before
[Porting a game](porting.md). sonarlib is at 0.x and its API changes between releases, so a port pins the version it
builds on.

## What a port is

A port compiles a decompiled game's code for the host and links sonarlib where the game used the console. The game
keeps its own logic; where it met the hardware, the port calls the library at seams.

Kits take the place of the hardware-facing code of the game's middleware, and the game's own files that call GX
become seam files the port writes. Both draw with `sonar/render.h`, and nothing of GX is translated or interpreted.
The Dolphin SDK kit, `sonar::kit_dolphin_sdk`, defines the SDK's OS, video, pad, card, disc and audio functions once,
under their own names, so the game keeps calling them as its decompilation has it. The port's own code starts the
library, runs the game's ticks and mounts the game's data, which its importer converts from the player's own disc.

## Trying it

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
./build/dev/examples/first
```

The tests run headless. `first` is the program below: a window with a quad moving across it. `build/dev/examples/`
also holds `game_thread`, the same quad in game-thread mode, and `saves`, which uses files and the save store.

## Using the package

To install the library for a port's build:

```sh
cmake --preset release
cmake --build --preset release
cmake --install build/release --prefix /opt/sonarlib
```

A program finds it with `find_package` and links `sonar::sonar`, the whole library, or the modules it uses one by
one, such as `sonar::core` and the kits:

```cmake
cmake_minimum_required(VERSION 3.25)
project(first LANGUAGES C CXX)

find_package(sonarlib 0.3 REQUIRED)
add_executable(first main.c)
target_link_libraries(first PRIVATE sonar::sonar)
```

Configure it with `-DCMAKE_PREFIX_PATH=/opt/sonarlib`. The project enables C++ because the static libraries are C++
inside. A build without CMake can use the shared library's `sonarlib` pkg-config file.
[Building and packaging](building.md) has the presets, options and targets.

sonarlib is tested only on 64-bit Linux with Vulkan. Windows, macOS, 32-bit, Direct3D 12 and Metal are build targets
but untested.

## A first program

This program starts the library, opens a window on the GPU and moves a quad across it, one step a tick. It is the
repository's `examples/first/main.c`, which the tests build and run:

<!-- example: examples/first/main.c -->
```c
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

#include <stdio.h>
#include <stdlib.h>

typedef struct game {
    sl_mesh quad;
    sl_material flat;
    float x, speed;
    uint64_t tick_limit; /* 0: until the window is closed */
} game;

static const float quad_vertices[4][3] = {
    {-0.1f, -0.1f, 0.0f}, {0.1f, -0.1f, 0.0f}, {0.1f, 0.1f, 0.0f}, {-0.1f, 0.1f, 0.0f}};
static const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};

/* Once a tick: advance the game, then record its frame. */
static void tick(void* user, const sl_tick_info* info) {
    game* g = user;
    if (g->tick_limit && info->index >= g->tick_limit) {
        sl_runtime_quit();
        return;
    }
    g->x += g->speed;
    if (g->x > 0.9f || g->x < -0.9f)
        g->speed = -g->speed;

    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return;
    sl_view_desc view_desc = {SL_SIZE(sl_view_desc)};
    view_desc.camera.view = (sl_mat34){{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    view_desc.camera.projection = (sl_mat44){{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}}};
    view_desc.viewport = (sl_viewport){0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    view_desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    view_desc.clear_color = (sl_vec4){0.1f, 0.1f, 0.15f, 1.0f};
    view_desc.clear_depth = 1.0f;
    const sl_view view = sl_frame_view(frame, &view_desc);

    /* The quad's transform has an identity, so the library blends it between frames. */
    const sl_mat34 world = {{{1, 0, 0, g->x}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    const sl_xform xform = sl_xform_set(frame, SL_ID(1, 0), &world, 0);

    sl_draw_desc draw = {SL_SIZE(sl_draw_desc)};
    draw.mesh = g->quad;
    draw.material = g->flat;
    draw.xforms = &xform;
    draw.xform_count = 1;
    draw.color = (sl_vec4){1.0f, 0.8f, 0.2f, 1.0f};
    (void)sl_frame_draw(frame, view, &draw);
    (void)sl_frame_submit(frame);
}

/* Once an image: draw the two latest frames blended at alpha. */
static void present(void* user, float alpha, uint64_t present_ns) {
    (void)user;
    (void)present_ns;
    (void)sl_render_present(alpha);
}

/* Each pass of the loop: handle the platform's events. */
static void pump(void* user, uint64_t now_ns) {
    (void)user;
    (void)now_ns;
    (void)sl_window_pump();
    if (sl_window_quit_requested())
        sl_runtime_quit();
}

int main(int argc, char** argv) {
    const uint64_t tick_limit = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "first";
    const sl_result result = sl_init(&init);
    if (result != SL_OK) {
        fprintf(stderr, "sl_init: %s\n", sl_result_string(result));
        return 1;
    }

    sl_render_desc render = {SL_SIZE(sl_render_desc)};
    render.sink = SL_RENDER_SINK_GPU; /* a 640 x 480 main target by default */
    sl_window_desc window_desc = {SL_SIZE(sl_window_desc)};
    window_desc.title = "First";
    if (tick_limit)
        window_desc.flags = SL_WINDOW_VIRTUAL;
    sl_window window = {0};
    if (sl_window_init(NULL) == SL_OK && sl_render_init(&render) == SL_OK)
        window = sl_window_create(&window_desc);
    if (!window.id) {
        sl_shutdown();
        return 1;
    }

    const sl_vertex_attribute position = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    sl_mesh_desc mesh_desc = {SL_SIZE(sl_mesh_desc)};
    mesh_desc.vertex_count = 4;
    mesh_desc.vertex_stride = sizeof quad_vertices[0];
    mesh_desc.attributes = &position;
    mesh_desc.attribute_count = 1;
    mesh_desc.index_count = 6;
    mesh_desc.index_format = SL_INDEX_U16;
    mesh_desc.vertices = quad_vertices;
    mesh_desc.indices = quad_indices;
    sl_material_desc material_desc = {SL_SIZE(sl_material_desc)};
    material_desc.cull = SL_CULL_NONE;
    game g = {sl_mesh_create(&mesh_desc), sl_material_create(&material_desc), 0.0f, 0.02f, tick_limit};

    sl_runtime_desc runtime = {SL_SIZE(sl_runtime_desc)}; /* ticks at the video rate, 60000/1001 */
    if (sl_runtime_start(&runtime) == SL_OK) {
        sl_loop_desc loop = {SL_SIZE(sl_loop_desc)};
        loop.tick = tick;
        loop.present = present;
        loop.pump = pump;
        loop.window = window; /* images at the window's pacing */
        loop.user = &g;
        (void)sl_runtime_run(&loop);
    }

    sl_render_stats stats = {SL_SIZE(sl_render_stats)};
    const int failed = sl_render_get_stats(&stats) != SL_OK || stats.frames_presented == 0 || stats.problems != 0 ||
                       stats.overflows != 0;
    sl_mesh_release(g.quad);
    sl_material_release(g.flat);
    sl_shutdown(); /* stops the runtime, the renderer and the window system */
    return failed;
}
```

## What the program does

`sl_init` starts the library. The window system starts before the renderer, so the GPU device shares its video
driver, and the window is made after the renderer, so it presents through the device from the start. Every
descriptor is sized with `SL_SIZE`, and a zeroed field takes its documented default.

The mesh and the material are made once and drawn by handle every tick. A material without a combiner draws the
vertex color times the draw's color. A port's materials come from the game's GX material state instead, each compiled
to shaders of its own ([Rendering](rendering.md)).

`sl_runtime_run` makes the calling thread the tick thread and calls the program back. `tick` runs once a tick: it
advances the game and records its frame, a view, a transform and a draw, then `sl_frame_submit`. `present` runs once
an image and draws the two latest frames blended at `alpha` with `sl_render_present`. `pump` drains the platform's
events on each pass of the loop. The game advances at a fixed rate whatever the display does, and the transform's
identity, `SL_ID(1, 0)`, pairs it with the last frame's, so the quad moves smoothly at 60, 144 or any other rate.

A game that runs its own main loop and threads uses game-thread mode instead: its thread waits for each tick with
`sl_tick_wait` while the main thread presents. `examples/game_thread` shows it, and
[Ticks, frames and interpolation](time-and-frames.md) explains both modes.

A real program binds its window to the video settings with `sl_window_settings_bind`, which gives it the
`sonar.video.*` settings and the fullscreen keys. At the end the program releases what it made, and `sl_shutdown`
stops every module still running.

Given a tick count, as in `first 60`, the program quits after that many ticks and opens its window virtual
(`SL_WINDOW_VIRTUAL`): it presents through the device but shows nothing on the desktop. The tests run it that way, and
it exits 1 when no frame reached the window or the renderer refused a call.

## Where to go next

[Porting a game](porting.md) covers a port's layout, its seams and the rules for moving the game's code onto a 64-bit
host. [Rendering](rendering.md) describes the renderer, and [Kits and formats](kits-and-formats.md) the kits a port's
seams call. [Testing a port](testing.md) covers headless runs, replays and comparing frames with Dolphin.
