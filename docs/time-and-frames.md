# Ticks, frames and interpolation

sonarlib owns a game's clock. The game simulates in ticks at its own rate and records what it draws in each tick as a
frame. The library presents frames at whatever rate the display runs, blending the two latest at alpha, where the
image falls between the previous tick and the current one. Nothing the game computes depends on the display's rate, so
the same input gives the same ticks at 30 Hz, 144 Hz or uncapped. Read this page before writing the seam that ends the
game's frame. The clocks and the loop are in `sonar/runtime.h`, pacing in `sonar/window.h`, and frames in
`sonar/render.h` ([Rendering](rendering.md#recording-a-frame)).

## Starting the runtime

`sl_runtime_start` starts the clocks after `sl_init` and begins tick 0 on the calling thread, which becomes the tick
thread. A zeroed field of its descriptor takes its default: the tick rate is the video rate, the video rate is NTSC's
`{60000, 1001}` (`{50, 1}` for PAL), and ticks are fixed steps (`SL_TICK_FIXED`).

```c
sl_runtime_desc rd = {SL_SIZE(sl_runtime_desc)};
rd.tick_rate = sl_rate_divide((sl_rate){60000, 1001}, 2); /* a 30 Hz game: two retraces a tick */
sl_result result = sl_runtime_start(&rd);
```

`sl_runtime_stop` stops the clocks, and so does `sl_shutdown`.

## The tick clock

The tick clock computes each tick's time from its index in integers, so no error builds up however long a session
runs. In fixed mode, after a stall at most `catch_up_limit` ticks (4 by default) run back to back and the rest are
dropped, so the game slows instead of spiraling. In variable mode (`SL_TICK_VARIABLE`) the game steps by
`sl_tick_info.elapsed_ns`.

`sl_clock_set_rate` changes the rate from the next tick; a game that sets retraces per tick, as the SDK's frame-rate
calls do, uses `sl_clock_set_retraces_per_tick`. `sl_clock_pause` stops simulation time until `sl_clock_resume`. The
console never paused on focus loss, so a port decides whether it does. Each tick boundary runs the library's per-tick
work, such as settings that apply per tick and file reads that complete there.

## The retrace clock

Games run code on the console's retrace interrupt apart from their frame loop: a pad manager reads the pads every
retrace, a load screen waits for retraces. A retrace clock runs beside the tick clock; a tick at the video rate divided
by n holds exactly n retraces.

- `sl_retrace_wait` waits for the next retrace. Use it for every retrace wait in the game except the one that ends the
  frame, which becomes `sl_tick_wait`.
- `sl_retrace_add_callback` runs a function on every retrace, like an interrupt handler. It may read the counters and
  the time and call nothing else in `sonar/runtime.h`.
- A retrace that falls while every thread is busy fires at the next wait, so the count per tick never changes.
- A wait for a retrace past the last one of the tick begins the next tick, so a load screen that waits only for
  retraces keeps time moving.

The video kit (`sonar::kit_vi`) and the Dolphin SDK kit put `VIWaitForRetrace` and the retrace callbacks on this clock
([Kits and formats](kits-and-formats.md#the-sdk-library-kits)). With the library's game threads, time also moves while
the tick thread waits on a queue, a mutex or a sleep ([Threads, time and memory](threads-and-memory.md)).

## Deterministic and paced runs

In deterministic mode (`sl_runtime_desc.deterministic`) time is virtual and starts at 0. A wait moves time to its
deadline at once, so ticks and retraces depend only on the waits the game makes. A headless run goes as fast as the
host allows and gives the same ticks, frames and hashes every time ([Testing a port](testing.md)). A paced run
(`paced`, which needs `deterministic`) is the same run shown in a window at the game's speed: each wait also waits for
the host clock to reach its deadline.

## Loop modes

A decompiled game owns its main loop and waits for the vertical blank in many places: the main loop, load screens,
error screens, memory card prompts. sonarlib runs such a loop in one of two ways.

### Game-thread mode

Game-thread mode is the usual mode for a source port. The game's own `main` runs on a game thread unchanged and owns
the ticks. The port replaces the wait that ends the game's frame, in the seam file that holds it:

```c
/* In the seam file that ends the game's frame, on the game thread. */
static void end_frame(sl_frame* frame) {
    sl_frame_submit(frame); /* hand the tick's frame to the presenter */
    sl_tick_wait(NULL);     /* wait for the next tick, begin it, run the tick boundary's work */
}
```

Every nested wait loop in the game works unchanged, since its other retrace waits call `sl_retrace_wait`. The main
thread pumps events and presents:

```c
while (!sl_window_quit_requested()) {
    sl_window_pump();
    const uint64_t present_ns = sl_window_frame_begin(window); /* waits as the window's pacing requires */
    const float alpha = sl_window_alpha(window, present_ns);
    sl_render_present(alpha);          /* blend the two latest frames at alpha */
    sl_window_present(window, alpha);  /* show it */
}
```

`examples/game_thread` is a whole program in this mode. At the end `sl_runtime_stop` fails the game thread's wait so
its main returns.

### Callback mode

Callback mode suits a program whose loop is easy to invert, such as a rewrite. `sl_runtime_run` owns the loop on the
thread that started the runtime and calls `pump`, `tick` and `present` in time order:

```c
static void pump(void* user, uint64_t now_ns) { (void)user; (void)now_ns; sl_window_pump(); }
static void tick(void* user, const sl_tick_info* info) { game_step(user, info); } /* records and submits a frame */
static void present(void* user, float alpha, uint64_t present_ns) { (void)sl_render_present(alpha); }

sl_loop_desc loop = {SL_SIZE(sl_loop_desc)};
loop.tick = tick;
loop.present = present;
loop.pump = pump;
loop.window = window; /* the window's pacing paces the images */
loop.user = game;
sl_result result = sl_runtime_run(&loop); /* until sl_runtime_quit */
```

Instead of a window, `present_rate` presents at a rate of its own and `uncapped` as often as the loop can. A window
and `uncapped` need real time, so a deterministic run with a window uses game-thread mode, paced. The callbacks must
not wait for ticks or retraces. `examples/first` runs in this mode.

## Input timing

Input is partitioned by deadlines, not by when the game reads it. An event belongs to the first tick or retrace whose
deadline is at or after its timestamp, so a pad read once a tick sees the state as of the tick's deadline, and code
that reads every retrace keeps the edges between. `sl_window_pump` drains the platform's queue only near the next
deadline, so a port that pumps at every present drains about once a tick even at 1000 images a second
([Windows and input](windows-and-input.md)).

## Presentation and pacing

### Each image

For each image the main thread waits in `sl_window_frame_begin` as the window's pacing requires, takes alpha for the
image's time with `sl_window_alpha`, blends and draws with `sl_render_present`, and shows it with `sl_window_present`.

Alpha never extrapolates: it runs from 0 at the previous tick's state to 1 at the current tick's, reached at the next
tick's deadline. Interpolation therefore adds up to one tick of latency, half a tick on average: about 8 ms at 60 Hz
and 17 ms at 30 Hz.

### Presentation delay

A tick's frame is submitted some time after the tick begins. A present in that gap has no frame for the current tick,
so it holds the latest frame, and the picture stops for a present, then jumps. With `sonar.video.present_delay` on (the
default), a window that interpolates shows the game slightly late instead: by the longest recent time from a tick's
start to its frame's submit, at most a quarter of a tick, eased so the shown time never runs backward.
`sl_render_stats.presents_held` counts the presents that still held. There is no delay on the tick thread, with
interpolation off, or in an unpaced deterministic run, so goldens and replays present as without it.

### Pacing modes

Each window has its own pacing, from `sl_window_desc.pacing`, `sl_window_set_pacing` or `sonar.video.pacing`:

| Pacing | Behavior |
|---|---|
| `SL_WINDOW_PACING_VSYNC` (default) | One image per refresh |
| `SL_WINDOW_PACING_MAILBOX` | Low-latency vsync: the newest image replaces the queued one; where missing, vsync with the limiter at the refresh rate |
| `SL_WINDOW_PACING_IMMEDIATE` | Present without waiting; tearing allowed |
| `SL_WINDOW_PACING_LIMITER` | Wait to a target rate, then present without waiting: for variable refresh rate displays and frame caps |

The limiter's rate is `sonar.video.frame_limit`, or the display's refresh rate. It schedules image n at its start plus
n periods, so its average rate doesn't drift, and an image more than a period late starts a new schedule instead of
rushing to catch up. A lost GPU device is logged once and not recovered; the game runs on.

### Interpolation on and off

`sonar.video.interpolation`, on by default, turns blending off for the player; it never changes what is simulated. Off,
each frame is presented once at alpha 1, as the game drew it: `sl_window_frame_begin` waits for a frame newer than the
last one presented, up to 100 ms so the window still pumps during a load. A window not bound to the video settings
always interpolates. `sl_window_frame_records` gives each image's timings.

## Interpolation

### What blends

The presenter matches the previous and current frames' items by identity and blends each pair at alpha:

| Item | Blend |
|---|---|
| Transforms | Rotation slerped, scale and translation lerped; element by element with `SL_XFORM_LERP` |
| Cameras | The view as a transform; the projection element by element |
| Draw values | Color, combiner registers and konst colors, fog values, indirect matrices, channel colors |
| Texture matrices | As transforms; a scroll that wraps blends the short way |
| Lights | Position and direction, with their transform |
| Frame meshes | Vertex positions, when the id, count and layout match |
| Particles | Each by its id: position, size, color and rotation |

At alpha 1 every transform and camera is bit-identical to the current frame's, and the blend uses no math library
calls, so it is the same on every host. A frame belongs to the tick in progress when it is submitted, not when it was
begun. Once a tick begins with no new frame, as during a load, the presenter holds the latest frame at alpha 1.

### 2D

A game builds its menus, HUD and text anew each tick, with no identity, so a moving window steps at the tick rate while
the scene glides. A kit that records such 2D gives each run of it an id made from what it draws and its order among
runs alike, and marks the draws `SL_DRAW_SMOOTH_2D`. With `sonar.video.smooth_motion` on, the presenter blends those
runs' positions, vertex colors and texture coordinates, so a window slides, a fade fades and a balloon follows the head
it is placed from. A run that matched no id pairs by its place with a run of the last frame drawn alike, so a balloon
opening grows smoothly. A triangle whose texture coordinates moved, such as a glyph that changed, shows as recorded.

A list the game rebuilds each tick in its own order, such as particle sprites, must not be marked: its quad k need not
be last tick's quad k. The Ninja kit's screen draws work this way ([Kits and formats](kits-and-formats.md)).

### Identity

A transform's identity is a 64-bit id, `SL_ID(owner, ordinal)`. The owner is a pointer or an integer, such as an
actor; the ordinal, below 2^24, tells its transforms apart, such as a joint index. Pointer owners change from run to
run, and so do frame hashes; an integer owner, such as an index into the game's arena, keeps them stable.

1. A kit or seam that knows its middleware's persistent objects passes their ids to `sl_xform_set`, `sl_frame_mesh`,
   `sl_frame_particles` and `sl_frame_instance`.
2. The port marks where the game dispatches each actor's draw with `sl_owner_begin` and `sl_owner_end`. Inside an
   owner, an item recorded with id 0 gets `SL_ID(owner, n)`, each kind counting from 0. Owners nest. Begin each owner
   once per frame, or its ids repeat.
3. For a game that walks an object more than once a frame, as once to draw it and again for its shadow, the port opens
   `sl_owner_begin_keyed` and asks `sl_owner_id(frame, key)` for each draw's id, the key being its own value for what
   is drawn, such as a model. The nth id of a key in an owner is the same every frame, whatever the game walked first.

Outside every owner, id 0 means no identity: the transform never blends. A draw matches by its first transform, its
mesh range and its material; an instance by its id, model and section; a view by `sl_view_desc.id`. An id may appear
once per frame: one given twice snaps.

### Snapping

A snapped item shows the current frame unblended. Snaps the game gives:

| Call | Snaps |
|---|---|
| `SL_XFORM_SNAP`, `sl_xform_snap(frame, id)` | One transform: a teleport, a respawn, a warp |
| `sl_owner_snap(frame, owner)` | Everything of the owner: an object that jumped |
| `sl_owner_forget(owner)` | The owner's items in the next frame: the object is gone and a new one may take its ids |
| `sl_owner_retire(owner)` | Every id the owner gives from its next begin, keyed ones too |
| `sl_view_snap(frame, view)` | The view's camera and everything its draws use: a camera cut |
| `sl_frame_snap_all(frame)` | Everything: a scene load |

Call `sl_owner_forget` when an object is destroyed, so a new object at a reused address doesn't blend with the old
one, and `sl_owner_retire` when a keyed owner ends. With the emu64 kit, `sl_emu64_forget` queues the forget for the
kit's next task.

The library also snaps an item with no match in the previous frame, a turn of more than 90 degrees in a tick, a move
further than `sl_render_desc.snap_distance` (off by default), most of a view's transforms jumping at once, and
everything after more than 250 ms of simulation time between frames. Each snap found only by these checks means a mark
is missing or identity paired two objects; mark a real turn past 90 degrees with `SL_XFORM_SNAP`. With the `render`
log module at debug level the presenter logs each such snap with its cause and id, whose owner part is `id >> 24`.

### Hierarchies

Blending a jointed model's world matrices can bend its limbs during a fast turn. A kit that knows the hierarchy records
each joint with `sl_xform_set_joint(frame, id, world, root, flags)`. The joint is then shown at the blended root times
its blended transform relative to the root, and its turns and jumps are judged relative to the root, so a limb on a
spinning body keeps blending and a teleport snaps the root without breaking the pose.

### Looping motions

A looping motion, such as a gate's beam, adds a step to its frame each tick and starts again at its end. Blending the
pose after the wrap with the one before it runs the whole loop backward in one tick. The kit or seam that poses a
transform by a motion gives its phase: `sl_xform_set_phase(frame, xform, phase, period)`, the frame the pose was taken
at and the motion's length.

When the phase jumps by more than half the period, the presenter compares the step with the one before it. A loop
that closes, each part going on as the previous step went, blends as usual. A motion that restarted shows the current
pose with `sonar.video.smooth_motion` off, as the console did. With it on, the previous pose runs on at its rate to the
loop's last key, holds, and the current pose comes in from the start: a gate's 4 frames a tick in a loop of 30 shows
frames 28, 29, 1 and 2 at the quarters, as the console would have drawn it at those times.

### What a port supplies

| Part | Supplied by | Work per game |
|---|---|---|
| Identity of middleware-drawn objects, joints, particles and 2D | The kit | None |
| An owner hook at the game's draw dispatcher | The port | One edit |
| Snaps at camera cuts, teleports, respawns and warps | The port, or the kit where the middleware owns the camera | An edit at each site; the snap log finds missing ones |
| Blending, snapping rules, pacing | sonarlib | None |

## What stays at tick rate

The game's discrete outputs change only on ticks however fast the display runs: text, flipbook frames, animation keys
and level-of-detail choices. Audio mixes in its own 5 ms frames ([Audio](audio.md)). Simulation always runs at the
nominal rate, so the console's slowdowns under heavy load are not reproduced.
