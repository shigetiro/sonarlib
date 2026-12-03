# Ticks, frames and interpolation

sonarlib owns a game's clock. The game simulates in fixed ticks at its own rate, records what it draws in each tick
as a frame, and the library presents those frames at whatever rate the display runs, blending the two latest so that
motion is smooth. This page explains the clocks, the two ways a port hands its loop to the library, how frames are
paced and blended, and what a port marks so that blending is right. Read it before writing the seam that ends the
game's frame.

The API is in `sonar/runtime.h` (the clocks and the loop), `sonar/window.h` (presentation and pacing) and
`sonar/render.h` (frames and their identity). The headers give each function's full contract, and
[Rendering](rendering.md#recording-a-frame) describes what a frame holds.

## Terms

| Term | Meaning |
|---|---|
| Tick | One step of the game's simulation, at the game's rate |
| Tick rate | Ticks per second, an exact fraction (`sl_rate`): `{60000, 1001}` for NTSC's 59.94 Hz, `{30000, 1001}`, `{50, 1}` |
| Retrace | One vertical retrace of the console's video output, at the video rate |
| Frame | What the game records during a tick: views, transforms, lights and draws (`sl_frame`) |
| Presented frame, or image | One picture shown in a window. A tick can have none, one or many. |
| Alpha | Where an image sits between the previous tick and the current one, from 0 to 1 |

Simulation runs only on ticks. Presentation only samples the two latest frames. Nothing the game computes depends on
the display's rate, so the same input gives the same ticks at 30 Hz, 144 Hz or uncapped.

## Starting the runtime

`sl_runtime_start` starts the clocks after `sl_init` and begins tick 0 on the calling thread, which becomes the tick
thread. Its descriptor sets the clocks:

| Field | Default | Meaning |
|---|---|---|
| `tick_rate` | the video rate | Ticks per second |
| `video_rate` | `{60000, 1001}` | Retraces per second; `{50, 1}` for PAL |
| `tick_mode` | `SL_TICK_FIXED` | Fixed steps, or `SL_TICK_VARIABLE` for a game that measures elapsed time |
| `catch_up_limit` | 4 | Most ticks run back to back after a stall |
| `deterministic` | off | Virtual time instead of the host's |
| `paced` | off | A deterministic run shown at the game's speed |

```c
sl_runtime_desc rd = {SL_SIZE(sl_runtime_desc)};
rd.tick_rate = sl_rate_divide((sl_rate){60000, 1001}, 2); /* a 30 Hz game: two retraces a tick */
sl_result result = sl_runtime_start(&rd);
```

`sl_runtime_stop` stops the clocks, and `sl_shutdown` stops them too. `sl_runtime_time_ns` reads the runtime's clock:
the host's, or virtual time in deterministic mode.

## The tick clock

The tick clock computes each tick's time from its index with exact integer arithmetic, so no error builds up however
long a session runs.

- **Fixed mode.** Simulation time advances by exactly one period a tick. After a stall, at most `catch_up_limit`
  ticks are due back to back; the rest are dropped, so simulation time slows instead of spiraling.
  `sl_tick_info.dropped` reports the ticks dropped before a tick.
- **Variable mode.** Simulation time advances by the real time between tick starts, clamped to `catch_up_limit`
  periods, and the game steps by `sl_tick_info.elapsed_ns`.
- **Rate changes.** `sl_clock_set_rate` changes the rate from the next tick on, and the tick in progress keeps its
  end, so blending across the change stays exact. A game that sets a number of retraces per tick, as the SDK's
  frame-rate calls do, uses `sl_clock_set_retraces_per_tick`: 2 is 30 Hz at NTSC's video rate.
- **Pause.** `sl_clock_pause` stops simulation time: nothing falls due, and a wait for the next tick blocks until
  another thread calls `sl_clock_resume`. The console never paused on focus loss; a port decides whether it does.

Each tick's `sl_tick_info` gives its index, its start in simulation time, the time since the previous tick, its
deadline on the runtime's clock and its rate. `sl_tick_count` and `sl_tick_next_deadline_ns` are readable from any
thread.

Each tick boundary runs the library's per-tick work before the game continues: settings that apply per tick
([Settings and the overlay](settings-and-overlay.md)) and file reads that complete at the boundary
([Files and saves](files-and-saves.md)).

## The retrace clock

The console raised a retrace interrupt at the video rate, and games run code on it apart from their frame loop: a pad
manager reads the pads every retrace, a load screen waits for retraces. sonarlib keeps a retrace clock beside the tick
clock.

- A tick at the video rate divided by n holds exactly n retraces, the first on the tick's deadline.
- `sl_retrace_wait` waits for the next retrace. Use it for every retrace wait in the game except the one that ends
  the frame, which becomes `sl_tick_wait`.
- `sl_retrace_add_callback` runs a function on every retrace, like an interrupt handler; up to 16 can be registered.
  It may read the counters and the time and call nothing else in `sonar/runtime.h`.
- `sl_retrace_count` is the console's retrace counter.
- A retrace that falls while every thread is busy fires at the next wait, so the count per tick never changes, and
  retraces never run ahead of the ticks.
- The tick thread owns the ticks. When it waits for a retrace past the last one of its tick, the wait begins the
  next tick, so a loop that waits only for retraces, such as a load screen's, keeps time moving.

The video kit (`sonar::kit_vi`) puts the SDK's VI library on this clock, and the Dolphin SDK kit defines
`VIWaitForRetrace`, the retrace count and the pre- and post-retrace callbacks on it
([Kits and formats](kits-and-formats.md#the-sdk-library-kits)).

With the library's game threads (`sonar/os.h`), each retrace raises an interrupt that runs the callbacks in interrupt
context and wakes the threads waiting for it, and time keeps moving while the tick thread waits on a queue, a mutex or
a sleep, as the console's video interrupt kept coming while its CPU idled. [Threads, time and
memory](threads-and-memory.md) explains game threads and the CPU token.

## Deterministic and paced runs

In deterministic mode (`sl_runtime_desc.deterministic`) time is virtual and starts at 0. A wait moves time to its
deadline at once, so ticks and retraces depend only on the waits the game makes, never on the host. A headless run
then goes as fast as the host can run the game, and gives the same ticks, frames and hashes every time
([Testing a port](testing.md)).

A paced run (`sl_runtime_desc.paced`, which needs `deterministic`) shows a deterministic run in a window at the game's
speed. Before time moves to a deadline, the run waits for the host clock to reach that deadline on its schedule.
Virtual time still moves only to deadlines, so the paced run is the unpaced one tick for tick and retrace for retrace;
only when each step happens on the host changes. A jump more than one retrace period late moves the schedule instead
of hurrying through the time it missed, and a resume after a pause sets the schedule again.

## Loop modes

A decompiled game owns its main loop and waits for the vertical blank in many places: the main loop, load screens,
error screens, memory card prompts. sonarlib supports two ways to run such a loop.

### Game-thread mode

Game-thread mode is the usual mode for a source port. The game's own `main` runs on a game thread unchanged, and that
thread starts the runtime and owns the ticks. The port replaces the wait that ends the game's frame, in the seam file
that holds it, with a submit of the recorded frame and `sl_tick_wait`:

```c
/* In the seam file that ends the game's frame, on the game thread. */
static void end_frame(sl_frame* frame) {
    sl_frame_submit(frame); /* hand the tick's frame to the presenter */
    sl_tick_wait(NULL);     /* wait for the next tick, begin it, run the tick boundary's work */
}
```

Every nested wait loop in the game works unchanged, since its other retrace waits call `sl_retrace_wait`. The main
thread is left to pump events and present:

```c
while (!sl_window_quit_requested()) {
    sl_window_pump();
    const uint64_t present_ns = sl_window_frame_begin(window); /* waits as the window's pacing requires */
    const float alpha = sl_window_alpha(window, present_ns);
    sl_render_present(alpha);          /* blend the two latest frames at alpha */
    sl_window_present(window, alpha);  /* show it */
}
```

`examples/game_thread` is a whole program in this mode: the game's main on a game thread of the CPU model
([Game threads](threads-and-memory.md#game-threads)), the main thread presenting, and at the end `sl_runtime_stop`,
which fails the game thread's wait so that its main returns.

### Callback mode

Callback mode suits a program whose loop is easy to invert, such as a rewrite. `sl_runtime_run` owns the loop on the
thread that started the runtime and calls three callbacks in time order:

1. `pump(now_ns)` reports the platform's events before anything due by `now_ns` begins, so every event reaches the
   tick its timestamp falls in at any presentation rate;
2. `tick(info)` simulates one tick;
3. `present(alpha, present_ns)` draws an image between the two latest frames.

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

The images can be paced three ways:

| Field | Images |
|---|---|
| `window` | At the window's pacing: each waits in `sl_window_frame_begin`, the ticks due by then begin, `present` draws at that time's alpha, and the loop presents the window |
| `present_rate` | At the rate's own event times, independent of the tick rate; zero presents once after each tick at alpha 1 |
| `uncapped` | As often as the loop can |

A window and `uncapped` need real time: a deterministic run with a window uses game-thread mode, paced. The callbacks
must not wait for ticks or retraces. `sl_runtime_quit` ends the loop from any thread.

A program whose renderer is its own code can also build each image in `present` from its previous and current game
state at alpha, instead of letting the library blend recorded frames. `examples/first`, the program of
[Getting started](getting-started.md#a-first-program), runs in callback mode with recorded frames.

## Input timing

Input is partitioned by deadlines, not by when the game happens to read it. Each tick has a deadline, its scheduled
start, and so does each retrace. An event belongs to the first partition whose deadline is at or after its timestamp,
and a pad read once a tick sees the state as of the tick's deadline. Code that reads the pads every retrace sees each
event in the retrace it fell in, so edges between game frames are kept.

`sl_window_pump` drains the platform's queue only near the next deadline, so the last pump before a deadline gets
every event delivered by then, and a game-thread port that pumps at every present drains about once a tick even at
1000 images a second. The result is that the same physical input gives the same ticks at any display rate.
[Windows and input](windows-and-input.md) covers devices, bindings and recording.

## Presentation and pacing

### Each image

For each image the presenter, on the main thread:

1. waits in `sl_window_frame_begin` as the window's pacing requires, which also applies settings that change per
   image, and returns the image's time on the runtime's clock;
2. takes alpha for that time with `sl_window_alpha`, which is `sl_clock_alpha` while the window interpolates, less
   the presentation delay when there is one (below);
3. blends and draws with `sl_render_present`, and shows the result with `sl_window_present`.

`sl_clock_alpha` never extrapolates: it runs from 0 at the previous tick's state to 1 at the current tick's, reached
at the next tick's deadline, and holds still while paused. Interpolation therefore adds up to one tick of latency,
half a tick on average. The presentation delay adds up to a quarter of a tick more, and is usually much less. One tick
is about 17 ms at 60 Hz and 33 ms at 30 Hz, so a port weighs smoothness against response for its own game.

### Presentation delay

A tick's frame is submitted some time after the tick begins, once the game has run the tick. A present in that time
finds no frame for the current tick, so it holds the latest frame at alpha 1, and the next present after the submit
blends again: the picture stops for a present, then jumps. The presenter drifts slowly against the ticks, so these
holds come in stretches of many ticks, each a small stutter.

With `sonar.video.present_delay` on (the default), a window that interpolates shows the game a delay D late:

- D follows how far into its tick each frame was submitted, as a fraction of a tick: the longest of the last 32 ticks,
  at most a quarter of a tick, and 0 with none measured;
- `sl_window_frame_begin` eases D toward that, up by at most an eighth of the time between two images and down by a
  thirty-second, so the shown time never runs backward and never jumps;
- `sl_window_alpha` takes alpha for the image's time less D. When that falls in the previous tick, the alpha is in that
  tick, and `sl_render_present` blends that tick's pair: the latest two frames while the current tick's frame is not
  in, and the pair the last present showed once it is.

Each image then shows only states the game computed, blended as before. A tick whose frame comes later than D still
holds. `sl_render_stats.presents_held` counts the presents that held, with the delay on or off.

There is no delay on the tick thread (a game-thread port presents after its tick's frame), with interpolation off, and
in an unpaced virtual run, where virtual time stands still while a tick runs so D stays 0. Goldens and replays
therefore present as without it. While paused D holds still, as alpha does. Off, `sl_window_alpha` is
`sl_clock_alpha`, and presents hold as before.

### Pacing modes

Each window has its own pacing, set by `sl_window_desc.pacing`, `sl_window_set_pacing` or the `sonar.video.pacing`
setting:

| Pacing | Behavior | Where the driver lacks it |
|---|---|---|
| `SL_WINDOW_PACING_VSYNC` (default) | FIFO present: one image per refresh | Mailbox, else immediate, with the limiter at the refresh rate |
| `SL_WINDOW_PACING_MAILBOX` | Low-latency vsync: the newest image replaces the queued one, never tearing | FIFO, else immediate, with the limiter at the refresh rate |
| `SL_WINDOW_PACING_IMMEDIATE` | Present without waiting; tearing allowed | Mailbox, else FIFO |
| `SL_WINDOW_PACING_LIMITER` | Sleep to a target rate, then present without waiting: for variable refresh rate displays and frame caps | Mailbox, else FIFO, still limited |

The limiter's rate is `frame_limit`, or the display's refresh rate for `{0, 0}`; the setting is
`sonar.video.frame_limit`. The window rebuilds its plan when the pacing, its display or that display's refresh rate
changes. An unknown refresh rate counts as 60 Hz.

The limiter schedules image n at its anchor plus n periods, with exact rate arithmetic, so its average rate does not
drift. An image up to one period late begins at once and keeps the schedule; one later than that starts a new schedule
instead of rushing images out to catch up. It sleeps to the deadline on Linux, and elsewhere spins the last stretch.

An image that showed nothing, a minimized window's or one whose present failed, waited for no swap, so the next image
begins no sooner than one refresh period after it: such images never spin a core. When presents keep failing, as
after a lost GPU device, the window logs it once and then tries only once in 64 images, while the game runs on, paced.
A lost device is not recovered.

### Interpolation on and off

The player turns blending off with the `sonar.video.interpolation` setting, which `sl_window_settings_bind` registers
with the window's other video settings ([Video settings](video-settings.md)). It is on by default; a port that wants
another default registers the setting first with its own. It changes what is shown, never what is simulated.

With interpolation off, each frame is presented once, at alpha 1, as the game drew it:

- `sl_window_frame_begin` first waits until a frame newer than the last one presented has been submitted, then for
  the limiter, so each frame goes to the next slot;
- a tick that ends with no frame submitted, as in a load, presents the held frame again, and the wait gives up after
  100 ms of host time, so the window still pumps;
- it does not wait while the runtime is paused or stopped, on the tick thread, with no render module, or while the
  overlay is shown, so the overlay stays responsive over the held frame;
- `sl_window_alpha` returns 1.

A window that is not bound to the video settings always interpolates.

### Frame records

Each window keeps records of its latest `SL_WINDOW_FRAME_RECORDS` (256) images: start and present times, CPU time,
the GPU's time when the render module times it, the interval since the previous image, the limiter's wait and the
alpha. `sl_window_frame_records` reads them, oldest first.

## Interpolation

### What blends

Each tick's frame keeps the identity of everything that moves. When presenting, the library matches items of the
previous and current frames by identity and blends each matched pair at alpha:

| Item | Blend |
|---|---|
| Transforms (`sl_xform_set`) | Decomposed: rotation slerped, scale and translation lerped, which avoids the flattening a component-wise matrix lerp gives under large rotations. One with a single axis, the other two scaled to nothing as in a direction alone, turns that axis along the shortest arc. `SL_XFORM_LERP` asks for an element-by-element blend instead, for shear and projections. |
| Cameras (`sl_view_desc.camera`) | The eye decomposed as a transform is; the projection element by element. A view over the scene (`SL_VIEW_OVER_SCENE`) with the view matrix and target of the scene view before it shows that view's blended camera, and its projection when the two are the same, so draws recorded in the scene's world stay in it |
| Normal matrices (`sl_xform_set_normal`) | Element by element, when the transform blends and both frames set one |
| Draw parameters | The draw's color, the combiner's registers and konst colors, the fog values, the indirect matrices, and the lighting channels' ambient and material colors. Integers are lerped and rounded to the nearest. A value that cannot be blended, such as a fog coefficient that is not finite, is the current frame's. |
| Texture matrices (`sl_draw_desc.texture_xforms`) | As transforms. A scroll that wraps blends the short way across the wrap, so a scrolling texture never runs backward. |
| Lights (`sl_frame_light`) | Their position and direction with their transform; their color and coefficients are the current frame's |
| Frame meshes (`sl_frame_mesh`) | Vertex positions, when the id matches and the vertex count, stride and attributes agree; other attributes are the current frame's. A kit's 2D, marked `SL_DRAW_SMOOTH_2D`, blends its vertex colors and texture coordinates too, matches only while `sonar.video.smooth_motion` is on, and pairs by place where its id matched none ([2D](#2d)) |
| Particles (`sl_frame_particles`) | Each particle by its own id within the set: position, size, color, and rotation the short way. A particle without a match appears unblended. |

The rotation blend uses no math library calls, so it gives the same result on every host. At alpha 1 every transform
and camera is bit-identical to the current frame's, so an image at alpha 1 is the frame as recorded.

A frame belongs to the tick in progress when it is submitted, not when it was begun: a game that begins its frame
before waiting for the retrace submits it in the next tick, and it blends as that tick's. While each tick submits one
frame, the two latest frames are the previous tick's and the current one's. Once a tick begins with no new frame, as
during a load or a stall, the presenter holds the latest frame at alpha 1 until the next arrives, rather than replay
the last step on every tick of the wait. A window presenting late ([Presentation delay](#presentation-delay)) holds
only when the tick its alpha is in has no frame yet.

### 2D

A game builds its menus, HUD and text anew each tick, with no identity: drawn at the tick's place, a moving window or
balloon steps at the tick rate while the scene around it glides, and is a tick ahead of the 3D it follows at a present
before the tick's end. A kit that records such 2D gives each run its own id, made from what it draws (its view, its
material, its texture, its kind, its vertex count and texture coordinates) and its order among the frame's runs alike,
and marks its draws `SL_DRAW_SMOOTH_2D`. With `sonar.video.smooth_motion` on, the presenter matches the runs by those
ids and blends their positions, their vertex colors and their texture coordinates, so a window slides, a fade fades
and a window that scales grows between the ticks, and a balloon placed from a head that blends follows it with no tick
of lead.

A run whose drawing changed takes another id. One that matched none pairs by its place instead, with a marked run of the
last frame that matched none either and is drawn alike: by one draw without transforms, in the same view, material,
textures, flags, class and anchor, with the same kind and vertex layout, the runs taken in the order the frames recorded
them. Of one vertex count, two runs pair where their boxes lie near and each triangle shows its texture at a crop of the
other's: a balloon whose rounded ends and middle are cropped to its size while it opens blends its corners' positions
and texture coordinates, and so opens smoothly instead of a step a tick. Of two counts, each triangle that lies near one
of the other's at such a crop pairs with it. Of the rest, one whose every corner lies at a paired one's grows out of
that seam from its corners' last places, as the middle a balloon opens between its ends, so no gap opens between them;
any other shows as recorded, as text that types out keeps its glyphs while the new one appears. A triangle whose texture
coordinates moved to another part of the texture, as a glyph turned another, a scroll or a flipbook's next frame, pairs
with none and shows as recorded, as does every run with the switch off. So does a run the kit is told is a list the game
rebuilds each tick in an order of its own, as its particles' sprites, which the kit does not mark: its quad k need not
be the last tick's quad k, and blending them would draw each sprite between two unrelated places. The GPU sink blends
the colors in the general and native shaders of a mesh with one color set that draws triangles or lines, and the texture
coordinates 0 as well where it has no coordinates 1; other marked meshes blend their positions alone. The Ninja kit's
screen draws are such a kit ([Kits and formats](kits-and-formats.md)).

### Identity

A transform's identity is a 64-bit id made of an owner and an ordinal: `SL_ID(owner, ordinal)`. The owner is a
pointer or an integer, such as an object, a model or an actor; the ordinal, below 2^24, tells its transforms apart,
such as a joint index. A pointer owner gives ids that differ from run to run, and so frame hashes that differ; an
integer owner, such as an index into the game's arena, keeps them stable.

There are three ways to give identity:

1. **Explicitly, from a kit or seam.** Code that knows the persistent objects of its middleware, models and joints,
   emitters and particles, cameras, passes their ids to `sl_xform_set`, `sl_frame_mesh`, `sl_frame_particles` and
   `sl_frame_instance`.
2. **By owner, from one hook per game.** The port marks the game's object draw boundaries, where the game dispatches
   each actor's draw, with `sl_owner_begin` and `sl_owner_end`. Inside an owner, a transform, frame mesh or instance
   recorded with id 0 gets `SL_ID(owner, n)`, each kind counting its own n from 0. Owners nest, each with its own
   count. Begin each owner once per frame, or its ids repeat.
3. **By owner and key, from the same hook.** For a game that walks an object more than once a frame, as once to draw
   it and again for its shadow, or whose draws in an object depend on what else it drew first, the port opens a keyed
   owner with `sl_owner_begin_keyed` and asks `sl_owner_id(frame, key)` for each draw's id, the key being its own
   value for what is drawn, such as a model or a strip. The nth id of a key in an owner is the same in every frame,
   whatever the game walked first; two owners that draw the same key take different ids. The counts are per frame, so
   a keyed owner may be begun any number of times. Outside every owner, `sl_owner_id` gives `SL_ID(key, n)`. Id-0
   items inside a keyed owner take the ids of the plain owner around it, or none.

Outside every owner, id 0 means no identity: such a transform shows the current frame's matrix and never blends.

A draw takes its identity from its first transform: the nth draw of a transform matches the nth draw of the transform
it blends from, when both draw the same range of the same mesh in the same material. A model instance with an id
matches its draws by the instance id, the model and the section instead, whatever order the instances were recorded
in. A view matches by `sl_view_desc.id`, or by its place among the frame's views when both have no id and are alike.

An id may appear once per frame. One given twice snaps every transform that has it, and an instance id given twice
matches nothing in that frame or the next.

### Snapping

A snapped item shows the current frame unblended. It snaps when:

| Cause | Snaps |
|---|---|
| No match in the previous frame | That item |
| `SL_XFORM_SNAP`, or `sl_xform_snap(frame, id)` | The transform and frame mesh with that id: a teleport, a respawn, a warp |
| `sl_owner_snap(frame, owner)` | Every transform, frame mesh and instance of the owner: an object that jumped |
| `sl_owner_forget(owner)` | In the next frame, the owner's items match nothing before it: the object is gone and a new one may take its ids |
| `sl_owner_retire(owner)` | From the owner's next begin, in this frame or a later one, every id it gives is new, its `sl_owner_id` ones too: the object ended and a new one may take its value |
| `sl_view_snap(frame, view)` | The view's camera and everything its draws use: a camera cut |
| `sl_frame_snap_all(frame)` | Everything, cameras included: a scene load |
| A turn of more than 90 degrees in one tick | That transform. One with a single axis turns by that axis's direction alone. |
| A move further than `sl_render_desc.snap_distance` times its scale, in a perspective view | That transform; 0, the default, never snaps by distance |
| More than half of a view's transforms turning or moving too far at once, at least four uses | The whole view, as an unmarked camera cut |
| More than 250 ms of simulation time between the two frames | Everything |

Call `sl_owner_forget` when an object is destroyed, so a new object at a reused address does not blend with the old
one. With the emu64 kit, `sl_emu64_forget` queues the forget for the kit's next task. A keyed owner's ids are not
reached by `sl_owner_forget` or `sl_owner_snap`, which take the ids made of the owner itself: call `sl_owner_retire`
when a keyed owner ends, and snap one of its ids with `sl_xform_snap`.

A snap is explained when the game gave it: a mark, a forget, a cut, a scene load, nothing to blend from, or a time gap.
It is unexplained when only the library's checks found it: a turn, a jump, a repeated id or a detected cut. Each
unexplained snap means a mark is missing or identity paired two different objects. A port marks a real turn past
90 degrees in one tick with `SL_XFORM_SNAP`. With the `render` log module at debug level, the presenter logs each
unexplained snap with the frame, the cause, the transform's id and its owner part (`id >> 24`), and the view of its
first draw; a port that logs its owners' keys as `SL_ID(owner, 0) >> 24` at the same level finds the owner by
searching the log. The development API counts snaps by cause ([Testing a port](testing.md)).

### Hierarchies

Blending the world matrices of a skinned or jointed model can bend its limbs during a fast whole-body turn. A kit that
knows the hierarchy records each joint with `sl_xform_set_joint(frame, id, world, root, flags)`, still giving its world
matrix:

- **Composing.** The presented joint is the presented root times the joint's blended transform relative to the root,
  so a joint lands where the root is shown, even when the root snapped.
- **Snapping.** Turns and jumps are judged relative to the root. A limb on a body spinning past 90 degrees in a tick
  keeps blending, and a teleport snaps the root without breaking the pose.
- **Fallback.** Relative blending needs the root in both frames under the same id. Without that, with
  `SL_XFORM_LERP`, or when the root's matrix cannot be inverted, the joint blends in world space.
- **Nesting.** A root that is itself a joint gives its own root, so a hierarchy is flattened to one level.

### Looping motions

A looping motion, such as a gate's beam or a door's lights, adds a step to its frame each tick and starts again at
its end. The tick after the wrap holds a pose near the motion's start, the tick before it one near its end, and a
blend between the two runs the whole loop backward in one tick. The library never sees the motion itself, only the
poses, so the kit or seam that poses a transform by a motion gives its phase:
`sl_xform_set_phase(frame, xform, phase, period)`, the frame the pose was taken at and the motion's length in the
same units.

When the phase of a matched pair moved by more than half the period, back as a loop run forward wraps or forward as
one run backward does, the pair's step is judged against the step before it, each of its parts alone: the move, the
turn and the scale. A motion run back by a step, as a door closes, has not wrapped and blends as any transform.

| The step at the wrap | Shows between the two ticks |
|---|---|
| A part runs back against the step before it and is more than one and a half times as long | The motion restarted. With `sonar.video.smooth_motion` on, the restart in parts (below); off, the current pose: the console showed the start at that tick |
| Every part goes on the way the step before it went | The ordinary blend: the loop's last key leads into its first, so the pose flows on |

At alpha 0 the previous pose shows and at alpha 1 the current one, as for every blend, and a held pose counts no
snap. The step before is the pair's own previous step, so a wrap is judged only after two pairs in a row that each
blended; the first pair after a cut or a new match blends as before. A transform with `SL_XFORM_LERP`, or without a
phase, blends as before. Its history restarts at a held pair, as at a snap.

With `sonar.video.smooth_motion` on (`sl_render_set_smooth_motion` for a renderer that follows no window), a restart
run forward, its place in the loop moved back, is shown in three parts. The step before went a number of the motion's
frames in a tick, its rate. Let `w` be the previous place in the loop, `c` the current one and `P` the period:

| Part | Alpha | Shows |
|---|---|---|
| On | 0 to `s1` = (`P` − 1 − `w`) / rate | The previous pose moved on by the step before, at its rate, up to the loop's last key, a frame before the period's end |
| Held | `s1` to `s2` | The pose at `s1` |
| In | `s2` = 1 − `c` / rate to 1 | The current pose less the step before, moved on to the current pose: the loop's start at `s2` |

Both are clamped to 0 to 1, and `s2` is at least `s1`. A motion at a constant rate moves as the console would have drawn
it at each present's time: a gate's 4 frames a tick in a loop of 30 shows frames 28, 29, 1 and 2 at the quarters, where
the hold shows 2 throughout. A game may wrap short of the period or drop the overshoot; the parts follow what the game
posed. A motion that speeds up or slows down is off by a part of one step, where the hold is off by a whole one. A loop
that closes but turns at its wrap, as an idle loop may, and steps back far enough to be taken for a restart, stays
within the step before of its two poses. A rate of more than half the period, or a place that moved forward at the wrap,
keeps the hold. The pair's history goes on across the parts, and normal matrices take the current frame's.

Sampling the motion at the fractional frame between ticks would show the restart exactly at any rate, but needs the
motion compiled where the present runs; the library goes on from the poses instead.

### What a port supplies

| Part | Supplied by | Work per game |
|---|---|---|
| Identity of middleware-drawn objects, joints and particles | The kit | None |
| Identity of the 2D drawn through the middleware's screen draws: menus, HUD, text | The kit | None |
| An owner hook at the game's draw dispatcher | The port | One edit |
| Snaps at camera cuts, teleports, respawns and warps | The port, or the kit where the middleware owns the camera | Edits at the game's cut and warp sites; the unexplained-snap log finds the missing ones |
| Blending, snapping rules, pacing | sonarlib | None |

## What stays at tick rate

These change only on ticks, however fast the display runs:

- the game's discrete outputs: text, flipbook texture frames, animation keyframes and level-of-detail choices made by
  game code;
- audio, which mixes in audio frames of its own, 5 ms by default, and never changes with the display rate
  ([Audio](audio.md)).

Simulation always runs at the nominal rate, so frame drops that happened on the console under heavy load are not
reproduced.
