// SPDX-License-Identifier: GPL-3.0-or-later
#include "scene.h"

#include <sonar/dump.h>
#include <sonar/fs.h>
#include <sonar/input.h>
#include <sonar/render.h>

#include <string.h>

/* ---- The game's state ------------------------------------------------------------------------------------- */

typedef struct tick30_body {
    float x, y, vx, vy;
} tick30_body;

#define TICK30_BALLS 6

tick30_body tick30_player;
tick30_body tick30_balls[TICK30_BALLS];
uint32_t tick30_rng;
uint32_t tick30_jumps;
uint64_t tick30_ticks;

static const float dt = 1.0f / 30.0f;
static const float gravity = 30.0f;
static const float wall = 20.0f;

static uint32_t next_random(void) {
    /* xorshift32: the same sequence on every host. */
    uint32_t x = tick30_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    tick30_rng = x;
    return x;
}

static float random_speed(void) { return (float)(next_random() % 2001u) / 100.0f - 10.0f; }

static void reset_state(void) {
    memset(&tick30_player, 0, sizeof tick30_player);
    tick30_rng = 0x2545f491u;
    for (int i = 0; i < TICK30_BALLS; ++i) {
        tick30_balls[i].x = (float)(i * 6) - 15.0f;
        tick30_balls[i].y = 10.0f + (float)i;
        tick30_balls[i].vx = random_speed();
        tick30_balls[i].vy = 0.0f;
    }
    tick30_jumps = 0;
    tick30_ticks = 0;
}

static void bounce_walls(tick30_body* b) {
    if (b->x < -wall || b->x > wall) {
        b->x = b->x < 0.0f ? -wall : wall;
        b->vx = -b->vx;
    }
}

static void step(const sl_input_gc_pad* pad, uint32_t presses) {
    tick30_body* p = &tick30_player;
    p->vx = (float)pad->stick_x * 0.15f;
    if (presses && p->y <= 0.0f) {
        p->vy = 12.0f;
        ++tick30_jumps;
    }
    p->vy -= gravity * dt;
    p->x += p->vx * dt;
    p->y += p->vy * dt;
    if (p->y < 0.0f) {
        p->y = 0.0f;
        p->vy = 0.0f;
    }
    bounce_walls(p);
    for (int i = 0; i < TICK30_BALLS; ++i) {
        tick30_body* b = &tick30_balls[i];
        b->vy -= gravity * dt;
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        if (b->y < 0.0f) {
            /* Each landing draws a new speed, so the random sequence depends on every earlier tick. */
            b->y = 0.0f;
            b->vy = 10.0f + (float)(next_random() % 500u) / 100.0f;
            b->vx = random_speed();
        }
        bounce_walls(b);
    }
    ++tick30_ticks;
}

static uint64_t hash_bytes(uint64_t h, const void* data, size_t size) {
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; ++i)
        h = (h ^ bytes[i]) * 0x100000001b3ull;
    return h;
}

static uint64_t hash_body(uint64_t h, const tick30_body* b) {
    h = hash_bytes(h, &b->x, sizeof b->x);
    h = hash_bytes(h, &b->y, sizeof b->y);
    h = hash_bytes(h, &b->vx, sizeof b->vx);
    return hash_bytes(h, &b->vy, sizeof b->vy);
}

static uint64_t hash_state(void) {
    uint64_t h = 0xcbf29ce484222325ull;
    h = hash_body(h, &tick30_player);
    for (int i = 0; i < TICK30_BALLS; ++i)
        h = hash_body(h, &tick30_balls[i]);
    h = hash_bytes(h, &tick30_rng, sizeof tick30_rng);
    h = hash_bytes(h, &tick30_jumps, sizeof tick30_jumps);
    return hash_bytes(h, &tick30_ticks, sizeof tick30_ticks);
}

/* ---- The scripted gamepad --------------------------------------------------------------------------------- */

typedef struct scripted_event {
    uint32_t at_us;   /* into the script's period */
    uint32_t on_tick; /* nonzero: exactly on this tick's deadline into the period instead */
    uint16_t type;
    uint16_t code;
    int32_t value;
} scripted_event;

/* Repeats every 30 ticks. A tap inside one retrace, a hold across ticks, a press exactly on a tick's deadline, which
   belongs to that tick, and stick movement. */
#define SCRIPT_PERIOD_TICKS 30
static const scripted_event script[] = {
    {10000, 0, SL_INPUT_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, 20000},
    {40000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1},
    {45000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 0},
    {120000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1},
    {300000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 0},
    {350000, 0, SL_INPUT_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, -32000},
    {500000, 0, SL_INPUT_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, 0},
    {0, 16, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1},
    {600000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 0},
    {700000, 0, SL_INPUT_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, 32767},
    {801000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1},
    {802000, 0, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 0},
    {900000, 0, SL_INPUT_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, -12000},
};
#define SCRIPT_LENGTH (sizeof script / sizeof script[0])

/* ---- The frame ------------------------------------------------------------------------------------------- */

/* Identities: the player is owner 1's first transform, and owner 2 numbers the balls in order. */
#define OWNER_PLAYER 1u
#define OWNER_BALLS 2u

static const float quad_vertices[4][3] = {
    {-0.5f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}, {0.5f, 1.0f, 0.0f}, {-0.5f, 1.0f, 0.0f}};
static const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};

static sl_result start_render(sl_mesh* quad, sl_material* flat) {
    sl_render_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.max_views = 1;
    desc.max_draws = TICK30_BALLS + 1;
    desc.max_xforms = TICK30_BALLS + 1;
    desc.flags = SL_RENDER_HASH_FRAMES;
    sl_result result = sl_render_init(&desc);
    if (result != SL_OK)
        return result;
    const sl_vertex_attribute position = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    sl_mesh_desc mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertex_count = 4;
    mesh.vertex_stride = sizeof quad_vertices[0];
    mesh.attributes = &position;
    mesh.attribute_count = 1;
    mesh.index_count = 6;
    mesh.index_format = SL_INDEX_U16;
    mesh.vertices = quad_vertices;
    mesh.indices = quad_indices;
    mesh.debug_name = "quad";
    sl_material_desc material;
    memset(&material, 0, sizeof material);
    material.cull = SL_CULL_NONE;
    material.flags = SL_MATERIAL_UNLIT;
    material.debug_name = "flat";
    *quad = sl_mesh_create(&mesh);
    *flat = sl_material_create(&material);
    return quad->id && flat->id ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

static void draw_body(sl_frame* frame, sl_view view, sl_mesh quad, sl_material flat, uint64_t id, const tick30_body* b,
                      sl_vec4 color) {
    const sl_mat34 world = {{{1.0f, 0.0f, 0.0f, b->x}, {0.0f, 1.0f, 0.0f, b->y}, {0.0f, 0.0f, 1.0f, 0.0f}}};
    const sl_xform xform = sl_xform_set(frame, id, &world, 0);
    sl_draw_desc draw;
    memset(&draw, 0, sizeof draw);
    draw.mesh = quad;
    draw.material = flat;
    draw.xforms = &xform;
    draw.xform_count = 1;
    draw.color = color;
    draw.cls = SL_DRAW_CLASS_CHARACTER;
    (void)sl_frame_draw(frame, view, &draw);
}

/* Records the game's state as a frame and submits it; the frame's hash, or 0 when no frame could begin. */
static uint64_t record_frame(sl_mesh quad, sl_material flat) {
    sl_frame* frame = sl_frame_begin();
    if (!frame)
        return 0;
    /* The arena from above, x -22 to 22 and y -2 to 22, in an orthographic camera. */
    sl_view_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.camera.view = (sl_mat34){{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
    desc.camera.projection = (sl_mat44){{{1.0f / 22.0f, 0.0f, 0.0f, 0.0f},
                                         {0.0f, 1.0f / 12.0f, 0.0f, -10.0f / 12.0f},
                                         {0.0f, 0.0f, -0.5f, 0.5f},
                                         {0.0f, 0.0f, 0.0f, 1.0f}}};
    desc.viewport = (sl_viewport){0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    desc.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    desc.clear_color = (sl_vec4){0.1f, 0.1f, 0.15f, 1.0f};
    desc.clear_depth = 1.0f;
    const sl_view view = sl_frame_view(frame, &desc);
    draw_body(frame, view, quad, flat, SL_ID(OWNER_PLAYER, 0), &tick30_player, (sl_vec4){1.0f, 0.8f, 0.2f, 1.0f});
    sl_owner_begin(frame, OWNER_BALLS);
    for (int i = 0; i < TICK30_BALLS; ++i)
        draw_body(frame, view, quad, flat, 0, &tick30_balls[i], (sl_vec4){0.3f, 0.6f, 1.0f, 1.0f});
    sl_owner_end(frame);
    (void)sl_frame_submit(frame);
    return sl_render_frame_hash();
}

/* ---- The loop's callbacks --------------------------------------------------------------------------------- */

typedef struct run_context {
    const tick30_options* options;
    tick30_result* result;
    sl_rate tick_rate;
    uint64_t base_ns;
    sl_input_device pad;
    uint64_t next_event; /* index into the endless script */
    uint32_t pending_presses;
    sl_mesh quad;
    sl_material flat;
    uint64_t current_tick;
    double last_presented; /* in ticks: the image's place in simulation time */
} run_context;

static uint64_t event_time(const run_context* c, uint64_t index) {
    const scripted_event* e = &script[index % SCRIPT_LENGTH];
    const uint64_t period = (index / SCRIPT_LENGTH) * SCRIPT_PERIOD_TICKS;
    if (e->on_tick)
        return c->base_ns + sl_rate_time_ns(c->tick_rate, period + e->on_tick);
    return c->base_ns + sl_rate_time_ns(c->tick_rate, period) + e->at_us * 1000ull;
}

static void pump(void* user, uint64_t now_ns) {
    run_context* c = (run_context*)user;
    if (!c->options->replay) {
        if (!c->pad.id) {
            const sl_input_device_desc desc = {SL_INPUT_DEVICE_GAMEPAD, SL_INPUT_DEVICE_CAN_RUMBLE, 1, 0};
            c->pad = sl_input_device_add(&desc, c->base_ns);
        }
        for (uint64_t at = event_time(c, c->next_event); at <= now_ns; at = event_time(c, ++c->next_event)) {
            const scripted_event* e = &script[c->next_event % SCRIPT_LENGTH];
            const sl_input_event event = {at, e->type, e->code, e->value};
            (void)sl_input_device_event(c->pad, &event);
        }
    }
    sl_input_update();
}

static void on_retrace(void* user, uint64_t retrace) {
    run_context* c = (run_context*)user;
    sl_input_gc_pad pad;
    (void)retrace;
    if (sl_input_gc_read(0, SL_INPUT_VIEW_RETRACE, &pad) == SL_OK && (pad.pressed & SL_GC_BUTTON_A)) {
        ++c->pending_presses;
        ++c->result->presses;
    }
}

static void tick(void* user, const sl_tick_info* info) {
    run_context* c = (run_context*)user;
    sl_input_gc_pad pad;
    if (sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad) != SL_OK)
        memset(&pad, 0, sizeof pad);
    step(&pad, c->pending_presses);
    c->pending_presses = 0;
    if (c->options->plant_tick && info->index == c->options->plant_tick)
        ++tick30_jumps;
    const uint64_t frame_hash = record_frame(c->quad, c->flat);
    c->current_tick = info->index;
    c->result->dropped += info->dropped;
    if (info->index < TICK30_MAX_TICKS) {
        c->result->hashes[info->index] = hash_state();
        c->result->frame_hashes[info->index] = frame_hash;
        c->result->tick_count = (uint32_t)info->index + 1;
    }
    if (info->index >= c->options->ticks)
        sl_runtime_quit();
}

static volatile float presented_sink;

static void present(void* user, double alpha, uint64_t present_ns) {
    run_context* c = (run_context*)user;
    tick30_result* r = c->result;
    float sum = 0.0f;
    (void)present_ns;
    /* State sampling: every body between the frames of its previous and current tick, matched by identity. */
    sl_resolved_frame frame;
    if (sl_render_present((float)alpha, &frame) == SL_OK)
        for (uint32_t i = 0; i < frame.xform_count; ++i)
            sum += frame.xforms[i].m[0][3];
    presented_sink = sum;
    const double place = (double)c->current_tick - 1.0 + alpha;
    if (r->presents && place < c->last_presented)
        ++r->backward;
    c->last_presented = place;
    if (r->presents == 0 || alpha < r->alpha_min)
        r->alpha_min = alpha;
    if (r->presents == 0 || alpha > r->alpha_max)
        r->alpha_max = alpha;
    ++r->presents;
}

static int write_recording(void* user, const void* data, size_t size) {
    tick30_result* r = (tick30_result*)user;
    if (size > sizeof r->recording - r->recording_size)
        return 0;
    memcpy(r->recording + r->recording_size, data, size);
    r->recording_size += size;
    return 1;
}

/* ---- The run ---------------------------------------------------------------------------------------------- */

static sl_result start_dump(const tick30_options* options) {
    sl_fs_desc fs;
    memset(&fs, 0, sizeof fs);
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    sl_result result = sl_fs_init(&fs);
    if (result != SL_OK)
        return result;
    const sl_mount_desc mount = {"dumps", options->dump_dir, SL_MOUNT_WRITABLE | SL_MOUNT_CREATE, NULL, 0};
    sl_mount id;
    if ((result = sl_fs_mount(&mount, &id)) != SL_OK)
        return result;
    const sl_dump_desc dump = {"dumps:tick30.sldump", options->dump_tick};
    return sl_dump_request(&dump);
}

static sl_result start(const tick30_options* options, run_context* c) {
    sl_init_desc init;
    memset(&init, 0, sizeof init);
    init.api_version = SL_API_VERSION;
    init.app_name = "tick30";
    init.log_level = SL_LOG_WARN;
    sl_result result = sl_init(&init);
    if (result != SL_OK)
        return result;
    if ((result = sl_input_init(NULL)) != SL_OK)
        return result;
    if ((result = start_render(&c->quad, &c->flat)) != SL_OK)
        return result;
    sl_runtime_desc rd;
    memset(&rd, 0, sizeof rd);
    rd.tick_rate = c->tick_rate;
    rd.deterministic = options->deterministic;
    if ((result = sl_runtime_start(&rd)) != SL_OK)
        return result;
    c->base_ns = sl_runtime_time_ns();
    if ((result = sl_retrace_add_callback(on_retrace, c)) != SL_OK)
        return result;
    if (options->record) {
        sl_input_record_desc record = {write_recording, c->result, NULL, 0, {0}};
        if ((result = sl_input_record_start(&record)) != SL_OK)
            return result;
    }
    if (options->replay)
        result = sl_input_replay_start(options->replay, options->replay_size);
    if (result == SL_OK && options->dump_dir)
        result = start_dump(options);
    return result;
}

/* Not a static inside tick30_run: some compilers name that tick30_run.c, which the state-dump manifest's tick30_*
   would match, and it points into the caller's stack, so dumps must leave it out. */
static run_context context;

sl_result tick30_run(const tick30_options* options, tick30_result* result) {
    if (!options || !result || options->ticks == 0 || options->ticks >= TICK30_MAX_TICKS)
        return SL_ERROR_INVALID_ARGUMENT;
    memset(result, 0, sizeof *result);
    reset_state();
    run_context* c = &context;
    memset(c, 0, sizeof *c);
    c->options = options;
    c->result = result;
    c->tick_rate = sl_rate_divide((sl_rate){60000, 1001}, 2);
    result->hashes[0] = hash_state(); /* tick 0 began in sl_runtime_start, before the game ran */
    result->tick_count = 1;

    sl_result status = start(options, c);
    if (status == SL_OK) {
        result->frame_hashes[0] = record_frame(c->quad, c->flat); /* the first image's previous frame */
        sl_loop_desc loop;
        memset(&loop, 0, sizeof loop);
        loop.tick = tick;
        loop.present = present;
        loop.pump = pump;
        loop.present_rate = options->present_rate;
        loop.uncapped = options->uncapped;
        loop.user = c;
        status = sl_runtime_run(&loop);
    }
    if (status == SL_OK && options->record)
        status = sl_input_record_stop();
    sl_render_stats stats;
    sl_render_get_stats(&stats);
    result->render_problems = (uint32_t)(stats.problems + stats.overflows);
    sl_mesh_release(c->quad);
    sl_material_release(c->flat);
    sl_runtime_stop();
    if (options->dump_dir)
        sl_fs_shutdown();
    sl_shutdown();
    return status;
}
