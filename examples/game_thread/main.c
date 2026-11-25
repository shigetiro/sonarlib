// SPDX-License-Identifier: GPL-3.0-or-later
/* game_thread: the loop a source port runs, game-thread mode (docs/time-and-frames.md). The game's main runs on a game
   thread of the CPU model, owns the ticks and ends each frame with a submit and sl_tick_wait, as a port's seam does in
   place of the game's wait for the retrace. The main thread pumps the platform's events and presents.

   game_thread        runs until its window is closed
   game_thread TICKS  runs TICKS ticks in a virtual window, which opens nothing on the desktop, as the tests run it

   It exits 1 when no frame reached the window or the renderer refused a call. */
#include <sonar/os.h>
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

#include <stdio.h>
#include <stdlib.h>

static const float quad_vertices[4][3] = {
    {-0.1f, -0.1f, 0.0f}, {0.1f, -0.1f, 0.0f}, {0.1f, 0.1f, 0.0f}, {-0.1f, 0.1f, 0.0f}};
static const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};

/* The game's draw code, which a port's seam files hold: one quad at x. */
static void draw_quad(sl_frame* frame, sl_mesh quad, sl_material flat, float x) {
    sl_view_desc view_desc = {SL_SIZE(sl_view_desc)};
    view_desc.camera.view = (sl_mat34){{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    view_desc.camera.projection = (sl_mat44){{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}}};
    view_desc.viewport = (sl_viewport){0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    view_desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    view_desc.clear_color = (sl_vec4){0.1f, 0.15f, 0.1f, 1.0f};
    view_desc.clear_depth = 1.0f;
    const sl_view view = sl_frame_view(frame, &view_desc);

    const sl_mat34 world = {{{1, 0, 0, x}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    const sl_xform xform = sl_xform_set(frame, SL_ID(1, 0), &world, 0);
    sl_draw_desc draw = {SL_SIZE(sl_draw_desc)};
    draw.mesh = quad;
    draw.material = flat;
    draw.xforms = &xform;
    draw.xform_count = 1;
    draw.color = (sl_vec4){0.3f, 0.9f, 0.4f, 1.0f};
    (void)sl_frame_draw(frame, view, &draw);
}

/* The game's main, on the game thread: it starts the runtime, so this thread owns the ticks, and makes and releases
   the resources it draws with. It returns once the main thread stops the runtime. */
static void* game_main(void* arg) {
    (void)arg;
    sl_runtime_desc runtime = {SL_SIZE(sl_runtime_desc)}; /* ticks at the video rate, 60000/1001 */
    if (sl_runtime_start(&runtime) != SL_OK)
        return NULL;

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
    const sl_mesh quad = sl_mesh_create(&mesh_desc);
    const sl_material flat = sl_material_create(&material_desc);

    /* The game's own loop: a frame of game code, then the seam that ends it. */
    float x = 0.0f, speed = 0.02f;
    for (;;) {
        x += speed;
        if (x > 0.9f || x < -0.9f)
            speed = -speed;
        sl_frame* frame = sl_frame_begin();
        if (frame) {
            draw_quad(frame, quad, flat, x);
            (void)sl_frame_submit(frame); /* hand the tick's frame to the presenter */
        }
        if (sl_tick_wait(NULL) != SL_OK) /* wait for the next tick and begin it; fails once the runtime stops */
            break;
    }

    sl_mesh_release(quad);
    sl_material_release(flat);
    return NULL;
}

int main(int argc, char** argv) {
    const uint64_t tick_limit = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "game_thread";
    const sl_result result = sl_init(&init);
    if (result != SL_OK) {
        fprintf(stderr, "sl_init: %s\n", sl_result_string(result));
        return 1;
    }

    sl_render_desc render = {SL_SIZE(sl_render_desc)};
    render.sink = SL_RENDER_SINK_GPU;
    sl_window_desc window_desc = {SL_SIZE(sl_window_desc)};
    window_desc.title = "Game thread";
    if (tick_limit)
        window_desc.flags = SL_WINDOW_VIRTUAL;
    sl_window window = {0};
    if (sl_os_start(NULL) == SL_OK && sl_window_init(NULL) == SL_OK && sl_render_init(&render) == SL_OK)
        window = sl_window_create(&window_desc);
    /* The game's main on a game thread of the CPU model, which runs the game's threads as the console's OS did. */
    sl_os_thread_desc thread_desc = {SL_SIZE(sl_os_thread_desc)};
    thread_desc.entry = game_main;
    thread_desc.name = "main";
    const sl_os_thread game = window.id ? sl_os_thread_create(&thread_desc) : (sl_os_thread){0};
    if (!game.id || sl_os_thread_start(game) != SL_OK) {
        sl_shutdown();
        return 1;
    }

    /* The presenter: each image blends the two latest frames the game thread submitted. */
    while (!sl_window_quit_requested() && !(tick_limit && sl_tick_count() >= tick_limit)) {
        (void)sl_window_pump();
        const uint64_t present_ns = sl_window_frame_begin(window); /* waits as the window's pacing requires */
        const float alpha = sl_window_alpha(window, present_ns);
        (void)sl_render_present(alpha); /* SL_ERROR_NOT_FOUND until the first frame */
        (void)sl_window_present(window, alpha);
    }

    sl_runtime_stop(); /* the game thread's sl_tick_wait fails, and its main returns */
    (void)sl_os_thread_join(game, NULL);
    (void)sl_os_thread_destroy(game);
    sl_render_stats stats = {SL_SIZE(sl_render_stats)};
    const int failed = sl_render_get_stats(&stats) != SL_OK || stats.frames_presented == 0 || stats.problems != 0 ||
                       stats.overflows != 0;
    sl_shutdown(); /* stops the renderer, the window system and the CPU model */
    return failed;
}
