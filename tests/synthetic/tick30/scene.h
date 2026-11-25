// SPDX-License-Identifier: GPL-3.0-or-later
/* tick30: a small game that simulates at 30 Hz, half the NTSC video rate, on the public C API and the dev API's state
   dumps (sonar/dev/dump.h). A test program: the frame-rate sweep and the dump comparison run it.

   It runs in callback mode (runtime.h): the loop pumps a scripted gamepad into input, ticks the simulation and
   presents by state sampling at a chosen rate. A retrace callback counts A presses per retrace, as a console pad
   manager did, so presses shorter than a tick still count. Each tick ends with a hash of the game's state and records
   a frame of the player and the balls for the null render sink (render.h), which hashes it. The frame-rate sweep
   compares both hashes across presentation rates; the images blend the two latest frames by identity.

   The game's state is plain globals named tick30_*, so a state dump can find each one by name. */
#ifndef SONAR_TEST_TICK30_SCENE_H
#define SONAR_TEST_TICK30_SCENE_H

#include <sonar/runtime.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TICK30_MAX_TICKS 1024
#define TICK30_MAX_RECORDING 65536

typedef struct tick30_options {
    uint32_t ticks;       /* ticks to simulate after tick 0; 1 to TICK30_MAX_TICKS - 1 */
    sl_rate present_rate; /* zero: one image per tick, interpolation off */
    int32_t uncapped;     /* an image every pass of the loop; real time only */
    int32_t deterministic;
    int32_t record; /* capture the input partitions into tick30_result.recording */
    /* Replays a recording instead of the scripted gamepad. */
    const void* replay;
    size_t replay_size;
    /* A host directory: write a state dump (dump.h) there as dumps:tick30.sldump at the boundary of dump_tick. */
    const char* dump_dir;
    uint32_t dump_tick;
    /* Nonzero: count one jump too many on this tick, a known divergence for the state-dump check. */
    uint32_t plant_tick;
} tick30_options;

typedef struct tick30_result {
    uint64_t hashes[TICK30_MAX_TICKS];       /* the state hash after each tick, tick 0 first */
    uint64_t frame_hashes[TICK30_MAX_TICKS]; /* the hash of the frame each tick recorded (sl_render_frame_hash) */
    uint32_t tick_count;
    uint32_t dropped; /* ticks the catch-up limit dropped: simulation slowed, so timing-based checks do not hold */
    uint32_t presents;
    uint32_t backward;        /* images that showed a body earlier in time than the image before */
    uint32_t render_problems; /* sl_render_stats.problems + overflows at the end: zero when every frame was valid */
    double alpha_min;
    double alpha_max;
    uint32_t presses; /* A presses seen per retrace */
    uint8_t recording[TICK30_MAX_RECORDING];
    size_t recording_size;
} tick30_result;

/* Initializes the library, runs the scene and shuts the library down. Main thread. */
sl_result tick30_run(const tick30_options* options, tick30_result* result);

#ifdef __cplusplus
}
#endif

#endif
