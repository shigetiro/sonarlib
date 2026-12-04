# Getting started

This page takes you from a checkout of sonarlib to a first program that opens a window and draws with it. It is for
anyone about to write a port: read it first, then [Porting a game](porting.md). sonarlib is in early development:
its API still changes between releases, so a port pins the version it builds on.

## What a port is

A port compiles a decompiled GameCube game's code natively for the host and links it with sonarlib. The game keeps
its own logic. What it did through the console's hardware, it does through sonarlib:

- **Drawing.** The port replaces the game's rendering at seams. Kits replace the hardware-facing functions of the
  middleware the game uses, such as JSystem, and the game files that call GX directly become seam files, which the
  port substitutes with files of its own. Both draw with sonarlib's own renderer, `sonar/render.h`, directly or
  through a kit. sonarlib does not translate, emulate or interpret GX: each GX material compiles into native shaders
  of its own ([How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it)).
- **The SDK's other libraries.** The Dolphin SDK kit, `sonar::kit_dolphin_sdk`, is the glue that defines the SDK's OS,
  video, pad, memory card, disc and audio functions once, under their own names, on sonarlib's modules; it defines no
  GX function. A port links it and writes none of that glue itself, and the game keeps calling these functions as the
  decompilation has it. The MusyX kit, `sonar::kit_musyx`, does the same for MusyX's hardware layer, for a game whose
  sound is MusyX.
- **The rest.** The port's own glue starts the library, runs the game's ticks and mounts the game's data, which the
  port's importer converts from the player's own disc.

sonarlib owns the clock, the frame and the window, so every port gets the same presentation at any frame rate and
window size, and the same enhancements, each with a setting that turns it off. [Why sonarlib](why-sonarlib.md) says
what the library does for a port, and what it does not.

## Trying it

The `dev` preset builds the library, its tests and the examples, and runs the tests headless:

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
./build/dev/examples/first
```

`first` is the program of [A first program](#a-first-program) below: it opens a window and moves a quad across it
until you close the window. `build/dev/examples/` also holds `game_thread`, the same quad in game-thread mode, and
`saves`, files and the save store.

## Building and installing

To install the library for a port's build, on a 64-bit Linux host with the dependencies installed:

```sh
cmake --preset release
cmake --build --preset release
cmake --install build/release --prefix /opt/sonarlib
```

[Building and packaging](building.md) lists what the build needs, every preset and option, the shared library and the
host tools. sonarlib is tested on 64-bit Linux; Windows, macOS and 32-bit hosts are targets of the build but are not
tested.

## Using the package

A program finds the installed package with `find_package` and links `sonar::sonar`, the whole stable library. A port
can link the modules it uses one by one instead, such as `sonar::core` and the kits:

```cmake
cmake_minimum_required(VERSION 3.25)
project(first LANGUAGES C CXX)

find_package(sonarlib 0.3 REQUIRED)
add_executable(first main.c)
target_link_libraries(first PRIVATE sonar::sonar)
```

Configure it with `-DCMAKE_PREFIX_PATH=/opt/sonarlib`. The project enables C++ as well as C because the static
libraries are C++ inside and link the C++ runtime. [The targets](building.md#the-targets) lists every target, and
[the headers](building.md#the-headers) where each header lives. A build without CMake can use the `sonarlib`
pkg-config file of the shared library ([The shared library](building.md#the-shared-library)).

## A first program

This program starts the library, opens a window on the GPU and moves a quad across it, one step a tick. Each tick
records a frame; the library blends the two latest frames for each image the display shows. It is the repository's
`examples/first/main.c`, which the tests build and run:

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

**Start-up.** `sl_init` starts the library with its log and its crash handler. The window system
starts before the renderer, so the GPU device shares its video driver, and the window is created after it, so it
presents through the device from the start. Every descriptor is sized with `SL_SIZE`, and a zeroed field means its
documented default.

**Resources.** The mesh and the material are made once, before the loop, and drawn by handle every tick. A material
without a combiner draws with the fixed function: the vertex color times the draw's color. A port's materials come
from the game's GX material state, each compiled into shaders of its own ([Rendering](rendering.md)).

**The loop.** `sl_runtime_run` makes the calling thread the tick thread and calls back into the program:

| Callback | When | What it does here |
|---|---|---|
| `tick` | Once a tick, at the runtime's tick rate | Advances the game and records its frame: a view, a transform and a draw, then `sl_frame_submit`. |
| `present` | Once an image, at the window's pacing | Draws the two latest frames blended at `alpha` with `sl_render_present`; the loop then shows the window. |
| `pump` | Each pass of the loop | Drains the platform's events and quits when the window is closed. |

The game advances at a fixed rate whatever the display does. The transform's identity, `SL_ID(1, 0)`, lets the library
match it with the previous frame's and blend between them, so the quad moves smoothly at 60, 144 or any other rate.
[Ticks, frames and interpolation](time-and-frames.md) explains the clock, the identities and the pacing.

A port whose game runs its own main loop and threads does not use callbacks: the game's thread waits for each tick with
`sl_tick_wait` while the main thread presents. That is [game-thread mode](time-and-frames.md#game-thread-mode); this
program uses [callback mode](time-and-frames.md#callback-mode). `examples/game_thread` draws the same quad in
game-thread mode.

**Settings.** A real program binds its window to the video settings with `sl_window_settings_bind`, which gives it the
`sonar.video.*` settings and the fullscreen keys ([Binding a window](video-settings.md#binding-a-window)).

**Shutdown.** The program releases what it made, then `sl_shutdown` stops every module still running, the runtime, the
renderer and the window system among them, and destroys the window.

**Runs without a desktop.** Given a number, as in `first 60`, the program quits after that many ticks and opens its
window virtual (`SL_WINDOW_VIRTUAL`): the window presents through the device as any other does, but nothing appears on
the desktop. That is how the tests run it. It exits 1 when no frame reached the window or the renderer refused a call,
which `sl_render_get_stats` counts.

## Where to go next

- [Porting a game](porting.md): how a port is laid out, where its seams go, and how the game's data and code move onto
  the library.
- [Ticks, frames and interpolation](time-and-frames.md): the clock, the two loop modes and presentation.
- [Rendering](rendering.md): textures, meshes, materials and models, the frame a tick records, and the GPU sink.
- [Video settings](video-settings.md): every `sonar.video.*` setting.
- [Windows and input](windows-and-input.md) and [Files and saves](files-and-saves.md): the rest of the platform.
- [Kits and formats](kits-and-formats.md): the kits a port's seams call.
- [Testing a port](testing.md): headless runs, replays and golden images.
- `examples/` in the repository: this program, `game_thread` in game-thread mode, and `saves` with files and the save
  store, each a whole program the tests run.
