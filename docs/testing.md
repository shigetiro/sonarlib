# Testing a port

This page is for a port's developers. It shows how a port tests itself on sonarlib: headless and deterministic runs,
replays and device scripts, state hashes and dumps, frames compared with the original's in Dolphin, frame captures,
frame-rate sweeps, audio checks, performance budgets and the seam audit. Most of it uses the development API under
`sonar/dev/`. The last section describes sonarlib's own tests, for contributors.

The development API is outside the version promise: any release may change or remove it. Its headers are not
installed, and the shared library `libsonar` does not export it. A port uses it when it builds sonarlib as a
subdirectory, where its functions are in the static libraries. A player's build needs none of it.

## What a port checks

| Question | What answers it |
|---|---|
| Does the same run give the same state and frames every time? | [Deterministic runs](#headless-and-deterministic-runs), [state hashes](#state-hashes), frame hashes |
| Where do two runs part? | [State dumps](#state-dumps) and `sl-dump-compare` |
| Do the port's frames look like the original's? | [Goldens](#frames-compared-with-dolphin) and `sl-capture` |
| Does the port's game follow the original's under the same presses? | [State traces](#state-traced-in-dolphin) and `sl-capture trace` |
| Does a seam draw what the original drew? | [Frame captures](#frame-captures) |
| Does every frame rate show the same game? | [The frame-rate sweep](#the-frame-rate-sweep) |
| Does the audio play? | [Audio checks](#audio-checks) |
| What does a frame cost? | [Measured runs](#measured-runs), [budgets](#performance-budgets) and [GPU time](#gpu-time) |
| Does any game file still call GX outside the seams? | [The seam audit](#the-seam-audit) |

## The development API

| Header | What it gives |
|---|---|
| `sonar/dev/state.h` | A hash of the game's state at each tick boundary |
| `sonar/dev/dump.h` | State dumps: the game's global data and arenas written at a chosen tick |
| `sonar/dev/mem.h` | The arena directory a dump reads |
| `sonar/dev/input_script.h` | Device scripts: devices plugged in and worked at given retraces |
| `sonar/dev/goldens.h` | Port goldens: the frames a scenes file names, captured for `sl-capture compare` |
| `sonar/dev/render_capture.h` | Frame captures: a frame as triangles, materials and textures, compared triangle by triangle |
| `sonar/dev/render.h` | The render module's development controls, the blended frame a present shows, motion vectors |
| `sonar/dev/measure.h` | Measured runs: frames timed on the GPU sink |
| `sonar/dev/window.h` | The image a virtual window showed |
| `sonar/dev/audio.h` | The mix's frame counts and hash |
| `sonar/dev/alloc.h` | Counts of the allocations made through sonarlib's allocator, in all and per thread |
| `sonar/dev/gx_dff.h` | A reader of Dolphin's FIFO logs |
| `sonar/dev/gx_frontend.h` | The GX front end, the tests' reference ([below](#the-gx-front-end)) |

The development tools build with `SONAR_BUILD_TOOLS` and are not installed; a port runs them from sonarlib's build
tree:

| Tool | What it does | Hosts |
|---|---|---|
| `sl-symbols` | Writes a build's symbol manifest, which `sl-dump-compare` reads | ELF |
| `sl-dump-compare` | Names the variables that differ between two state dumps | ELF |
| `sl-replay` | Builds an input recording from a script, and prints a recording | all |
| `sl-capture` | Captures the original's frames and state in Dolphin, and compares a port's with them | all, with SDL 3; `dolphin` and `trace` on Linux and macOS |
| `gpu_timestamps` | A Vulkan layer and a script that time a program's GPU work | Linux |

`sl-seam-audit` is different: it installs with the package's `Tools` component
([The host tools](building.md#the-host-tools)), since a port's own build runs it.

### The GX front end

The GX front end, `sonar::gx_frontend` (`sonar/dev/gx_frontend.h`), reads GX command streams, such as the FIFO logs
Dolphin records (`sonar/dev/gx_dff.h`), and records frames from them. It is the reference of sonarlib's own tests:
the oracle compares what the GPU sink draws from Dolphin's FIFO logs with Dolphin's pictures of them, and the GX
scenes check what it makes of GX's registers. A port can use it the same way, in a reference program for differential
tests built with sonarlib as a subdirectory, since it is not installed: the same frame drawn through it and through
the port's seam, compared as [frame captures](#frame-captures).

It is development scaffolding, not a way to port. No core module, kit or format uses it. A player's build never
links it, and a port does not link it even to boot: a game file that calls GX is a seam on a kit from the port's first
build ([The GX front end](porting.md#the-gx-front-end)).

## Headless and deterministic runs

A test runs the port with nothing on the desktop and no host clock in the result:

- **Deterministic mode** (`sl_runtime_desc.deterministic`) makes time virtual: a wait moves time to its deadline at
  once, so ticks and retraces depend only on the game's own waits, and a run goes as fast as the host can run it. A
  paced run shows the same run at the game's speed
  ([Deterministic and paced runs](time-and-frames.md#deterministic-and-paced-runs)).
- **The null render sink** (`SL_RENDER_SINK_NULL`) has no GPU device. It checks each frame and, with
  `SL_RENDER_HASH_FRAMES` in `sl_render_desc.flags`, hashes it: `sl_render_frame_hash` gives the hash of the frame
  submitted last, the same on every host ([Checks and hashes](rendering.md#checks-and-hashes)). A test also checks
  that `sl_render_get_stats` counts no `problems`, `overflows` or `frames_invalid`.
- **The GPU sink with no window** draws into the main target, which `sl_render_read_pixels` reads back
  ([Reading pixels back](rendering.md#reading-pixels-back)). A virtual window (`SL_WINDOW_VIRTUAL`) opens nothing on
  the desktop: each present draws an image in memory, which `sl_window_read_pixels` reads. Bound to the video settings,
  it runs what a player's window of that size runs.
- **The null audio sink** (`SL_AUDIO_SINK_NULL`) has no device ([Audio checks](#audio-checks)).

With no window bound to the video settings, the GPU sink starts with specialized shaders off and in GX's exact steps,
so every classic material is drawn by the general shader. The general shader is an interpreter, which goes against
the library's design: a temporary fallback, planned for removal together with `sonar.video.specialized_shaders`
([How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it)). A test that draws with no window turns the
native shaders on with `sl_render_set_specialized_shaders(1)`; goldens and measured runs do it themselves.

A test that runs the port's own launch, which opens a platform window, sets `SDL_VIDEO_DRIVER=offscreen` and
`SDL_AUDIO_DRIVER=dummy` in its environment, so nothing shows on the desktop or plays. SDL's offscreen video needs a
Vulkan driver with headless surfaces, such as Mesa's lavapipe.

## Input for tests

### Recordings

A recording holds the input a run saw, and replaying it gives the game exactly the same input
([Recording and replay](windows-and-input.md#recording-and-replay)). A deterministic replay of a recording is the
basic regression test: its state and frame hashes stay the same until the game's code changes them.

`sl-replay build` writes a recording from a script, for a test that needs input no one played. The recording's start
block is empty. A script gives directives first, then one timed line a step:

```ini
# Press Start at retrace 60 for two retraces, then hold the stick right.
ticks 600
ports 1
0 0 connect
60 0 press start 2
120 0 move stick-x=127 30
```

| Line | Meaning |
|---|---|
| `ticks N` | The recording's length in ticks; required |
| `retraces-per-tick N`, `ports N`, `profile NAME` | The retraces a tick (1 by default), the ports (1 to 8, 4 by default) and the controller profile (`gamecube`) |
| `RETRACE PORT connect`, `RETRACE PORT disconnect` | A controller plugged in or out |
| `RETRACE PORT press BUTTON... HOLD` | Buttons held for `HOLD` retraces: `a`, `b`, `x`, `y`, `z`, `l`, `r`, `start`, `up`, `down`, `left`, `right` |
| `RETRACE PORT move AXIS=VALUE... HOLD` | Axes held for `HOLD` retraces: `stick-x`, `stick-y`, `substick-x`, `substick-y` (-128 to 127), `trigger-l`, `trigger-r` (0 to 255) |

`sl-replay show RECORDING` prints a recording: its counts, a `cut short` line when its run did not end it, its start
block, then each event and setting change with the tick and retrace it landed in. Both exit with 0 on success, 1 when
a script or recording is refused or a file cannot be read or written, and 2 on wrong arguments.

### Device scripts

A device script drives input at the level of host devices: gamepads and keyboards plugged in and worked through the
port's bindings, settings changed, and the window closed, each at a retrace of a deterministic run. The test loads it
with `sl_input_script_load` on the main thread, after `sl_input_init` and before the runtime starts. While it is
loaded, a window adds no host device, and the runtime runs only in deterministic mode at the script's video rate.

```c
static const char script[] =
    "0 0 add gamepad\n"
    "60 0 press start\n"
    "62 0 release start\n"
    "90 0 axis left-x 32767\n"
    "120 set sonar.video.render_scale=2\n"
    "600 close\n";

const sl_input_script_desc desc = {script, sizeof script - 1, {60000, 1001}};
sl_input_script_error error;
if (sl_input_script_load(&desc, &error) != SL_OK)
    fprintf(stderr, "line %u: %s\n", (unsigned)error.line, error.message);
```

A device is 0 to 15. A control is a gamepad button's or key's name without its prefix, lowercase with hyphens
(`south`, `start`, `dpad-up`, `a`, `return`, `space`). A stick axis (`left-x`, `left-y`, `right-x`, `right-y`) goes
from -32768 to 32767 and a trigger (`left-trigger`, `right-trigger`) from 0 to 32767. A `set` step takes a value as
`sl_settings_set_text` does. `close` closes the window as a player's close does.

## State hashes

A state hash finds the first tick at which two runs differ. The port registers each structure of the game's state
once, as bytes or through a function of its own, and at each tick boundary sonarlib hashes them in order with XXH3
(`sonar/dev/state.h`):

```c
#include <sonar/dev/state.h>

static void hash_actors(void* user, sl_state_hasher* hasher) {
    (void)user;
    for (const Actor* a = g_actors; a; a = a->next) /* follows the list, leaves out its pointers */
        sl_state_hash_bytes(hasher, &a->pos, sizeof a->pos);
}

static void on_hash(void* user, uint64_t tick, uint64_t hash) {
    fprintf((FILE*)user, "%llu %016llx\n", (unsigned long long)tick, (unsigned long long)hash);
}

sl_state_desc common = {"common_data", &g_common, sizeof g_common};
sl_state_add(&common);
sl_state_desc actors = {"actors", NULL, 0, hash_actors, NULL};
sl_state_add(&actors);
sl_state_listen(on_hash, log_file);
```

The thread that runs the boundary hashes the entries while no game thread runs, so the hash at tick `n` is of the
state the game left at the end of tick `n - 1`. `sl_state_get_hash` gives the latest. Entries cannot be removed. A
structure hashed as bytes includes its padding and pointers, which can differ between runs; a function leaves them
out. Two runs with the same input then print the same lines until they diverge.

## State dumps

A state dump names the variable where two runs part. `sl_dump_request` writes one at the boundary that begins a
given tick, before the boundary's other work, so it holds the same state as that tick's hash. `sl_dump_write` writes
one at once from the game's frame thread. A dump holds the executable's writable data, its load bias and build ID,
every arena with its heaps, and each game thread's stack range. Dumps work only for executables on ELF hosts;
elsewhere writing fails with `SL_ERROR_UNSUPPORTED`.

```c
#include <sonar/dev/dump.h>

const sl_dump_desc dump = {"user:dumps/tick600.sldump", 600};
sl_dump_request(&dump); /* written when tick 600 begins */
```

The dump holds no names. `sonar_add_symbol_manifest`, a CMake function of a build with sonarlib as a subdirectory,
writes a manifest of the build's symbols beside the target after each build, as `TARGET_FILE.slsym`:

```cmake
sonar_add_symbol_manifest(my_port EXCLUDE "adapter.c:*")
```

By default the manifest covers every writable data object but those of the C and C++ runtimes, the sanitizers and
sonarlib; `INCLUDE` and `EXCLUDE` choose by name, demangled name or `FILE:NAME` for a file-local variable.
`sl-dump-compare` then reads two dumps with their builds' manifests and names each variable that differs:

```sh
sl-dump-compare --symbols build/my_port.slsym run_a/tick600.sldump run_b/tick600.sldump
```

Pointers compare by what they point to, a symbol, an arena or a stack and an offset in it, so dumps of runs loaded at
different addresses compare equal when their state is. `--symbols` a second time gives the second dump's manifest,
`--ignore PATTERN` leaves variables out, `--no-arenas` compares the data alone, and `--max N` stops after `N`
differences (20 by default). It exits with 0 when the dumps are equal, 1 when they differ and 2 on an error.

## Frames compared with Dolphin

A port's goldens are its frames at named scenes, compared with the original's frames at the same scenes in Dolphin.
The game's own variables pick the frames, so the two runs need not take the same time to reach them.

### Scenes

A scenes file names each scene, one a line, by the values the game's variables hold at its frame, in hexadecimal. A
scene is the first frame whose keys hold every value its line gives. A key prefixed `port:` applies only to the port's
run, and `ref:` only to Dolphin's; `#` starts a comment.

```ini
title     mode=1
field     mode=3 room=c
pause     mode=3 room=c ref:pause_flag=1 port:paused=1
```

### The reference

`sl-capture dolphin` runs Dolphin headless with no input and its frame dumps on, and reads the game's variables with
Dolphin's MemoryWatcher. Every run uses the same Dolphin settings: no audio output, a fixed clock, no memory cards or
controllers, a single core, at 1x with enhancements off. It writes `frames.tsv`, `watch.tsv` (each change of a watched
value) and each scene's frame as `SCENE.png`.

```sh
sl-capture dolphin --dolphin /opt/dolphin/dolphin-emu-nogui --boot game.iso --scenes scenes.txt \
    --cache ~/.cache/my_port/ref --frame 80401230 --lag 1 \
    --watch mode=80401240 --watch room="80401250 1C" --watch pause_flag=80401260
```

A location is a hexadecimal address, then hexadecimal offsets for a pointer chain; `A-B` is the difference of two.
`NAME:8=` and `NAME:16=` keep the top 8 or 16 bits of the word read, the byte or the half-word at the location.
`--frame` is a value that changes once a frame, and `--lag N` reads frame `n`'s keys at frame `n - N`'s change.
`--check-counter NAME` fails the run unless the watched counter `NAME` equals each frame's number, which proves the
lag. `--cache DIR` writes into a folder keyed by Dolphin's version, the disc, the scenes and the command line, and does
nothing when that capture is done. `--set` and `--game-ini` add Dolphin settings. It exits with 0 when done, 1 when a
capture or scene fails and 2 on wrong arguments.

### The port's frames

The port opens the goldens with the same scenes file after `sl_render_init` on the GPU sink, and hands each frame's
keys over after it submits the frame:

```c
#include <sonar/dev/goldens.h>

/* Main thread. */
sl_goldens_open("scenes.txt", "port_frames");
/* ... start the game ... */
sl_result result = sl_goldens_serve(); /* returns once every scene is written */
sl_goldens_close();

/* Game thread, after each sl_frame_submit. */
const sl_goldens_key keys[] = {{"mode", g_mode}, {"room", g_room}, {"paused", g_paused}};
const sl_goldens_rect shown = {0, 0, 640, 448};
sl_goldens_frame(keys, 3, &shown);
```

A frame that is the first to match a scene waits while the main thread presents it at alpha 1 and writes the
shown rectangle as `SCENE.ppm`, beside `frames.tsv` and `scenes.tsv`. A goldens run draws with each material's own
shaders and never with one still compiling, always in GX's exact steps, with texture packs, generated mipmaps,
anisotropy, the LOD bias, bloom, ambient occlusion, lighting and shadows off. `sl_goldens_display` gives the run a
virtual window of a chosen size, bound to the video settings, so a capture shows what a player's window of that size
shows: those choices then follow the window's settings, and the main target follows the window from the run's first
frame, as it follows a player's window, so the first capture is drawn as the later ones are. Each scene also gets
`SCENE.window.ppm`, which the port's own tests compare with each other. Goldens need the GPU sink.

### Comparing

```sh
sl-capture compare --reference ~/.cache/my_port/ref/KEY --port port_frames --scenes scenes.txt
```

A scene fails when more than 1% of its pixels (`--share`) differ by more than 16 in any channel (`--threshold`).
`--added COLUMNS` compares the middle of a frame from a display wider than the game's. A run above render scale 1 is
not compared: `compare` refuses its frames.

```sh
sl-capture compare --port-reference port_frames --port wide_frames --scenes scenes.txt --added 214 \
    --threshold 8 --share 0 --uniform-sides
```

`--port-reference DIR` compares a run of the port with another of its runs instead of Dolphin's, each scene found by
name in that run's `scenes.tsv` and its frame of its line's size, with no columns added. A run at a wider display
draws the game's picture in its middle as the console's size does, but not byte for byte: core maps the game's columns
onto the wider frame in floats, which moves an edge's coverage by a few levels, so such a comparison takes a small
threshold rather than none. `--uniform-sides` also fails a scene whose added columns are not all one color, which
holds while every draw of the game keeps to its 4:3 picture and the frame clears the rest.

```sh
sl-capture compare --port-reference port_frames --port wide_frames --scenes scenes.txt --added 480 \
    --threshold 8 --share 0 --uniform-rows
```

Once a port marks its rules and bars `SL_VIEW_EDGES`, they reach the display's sides, so the sides are no longer one
color. `--uniform-rows` fails a scene whose added columns on a side are not one color along each row, as the clear's
and a rule's are, which a picture in the sides is not. A scene whose line in the scenes file gives `sides=any`, as one
whose effects reach past the frame, has neither `--uniform-sides` nor `--uniform-rows` checked, and only its middle is
compared. `sides=any` is not a key: the port's goldens skip it.

```sh
sl-capture compare --port-reference port_frames --port wide_frames --scenes scenes.txt --added 480 \
    --threshold 8 --share 0 --region status,0,0,256,117,left --region palette,400,330,240,150,right
```

Once the game's HUD is anchored to the display's sides, its picture at a wider display is no longer the console's in
its middle. `--region NAME,X,Y,W,H,ANCHOR` compares only the rectangles it names instead: each is X, Y, W and H in the
game's picture, found in the wider frame at the place its anchor gives a draw, `left` at its own X, `center` half the
added columns to its right and `right` all of them. A region fails as a scene does, when it is not inside the game's
picture, and when the reference shows it in one color, as such a region would match a frame that drew nothing there.
A failed region's difference is written as `SCENE_NAME_diff.png`. `--region` does not go with `--uniform-sides` or
`--uniform-rows`, since the anchored draws are in the added columns.

## State traced in Dolphin

`sl-capture trace` plays a port's presses into the original in Dolphin and reads the same game values from both, tick
by tick, so that the first tick where the port's game parts from the console's names the value and both sides of it.
Both sides are lined up on the game's own tick counter, the main loop's, never on time: a port that loads at once and a
console that shows a load screen still agree on the tick each press is read at.

The port writes its side as a table: a header of names, the tick's first, then one row per game tick of hexadecimal
values, or `-` for one it does not have. It writes the row at the last tick boundary of each game tick
(`sl_state_listen`), when the game has read the next tick's pad, and its columns `pad` and `pad_c` are the words 0 and 1
of the game's `PADStatus` for port 0 as the game read them. A game may set its tick back, as PSO does to 0 as the game
proper starts: a row whose tick is below the row before's begins the table's next part, rows are matched by part and
tick, and a tick of part 1 on is written `PART:TICK`, the part in decimal, as `--last` takes it too.

```sh
sl-capture trace --dolphin /usr/bin/dolphin-emu --boot game.iso --out dolphin_trace \
    --watches state.watch --pad port_trace.tsv --set Dolphin.Core.SlotA=1
sl-capture compare-trace --reference dolphin_trace/trace.tsv --port port_trace.tsv
```

The watches file names the same values at the console's addresses, one `NAME[:BITS]=LOCATION` a line as `--watch`
takes them, `#` starting a comment, the tick's watch first. `--pad FILE` plays the file's `pad` and `pad_c` columns into
Dolphin's first GameCube port through its Pipes controller, each row as soon as Dolphin's tick reaches the one before
it, so the game reads it at the same tick the port did; the sticks and triggers are set to their exact values. A row
where the game read another pad than the file's fails the run: the press came late. The run stops once it has written
the row of `--last`, by default the file's last tick. Dolphin runs as `sl-capture dolphin` runs it, with its frame
dumps off; a game that needs a memory card gets one with `--set`.

`compare-trace` compares the two tables on the ticks and the columns both have, values as numbers, `-` matching any,
and prints the first tick each differing column differs at, with both values. It exits with 0 when they agree, 1 when
they differ and 2 on wrong arguments.

## Frame captures

A frame capture compares what two recorders drew, not their pixels. With `SL_RENDER_CAPTURE_FRAMES` in
`sl_render_desc.flags`, each `sl_frame_submit` builds a capture, which `sl_capture_take` hands over on the game thread:
the frame's draws as triangles in clip space, with the colors and texture coordinates each combiner reads, and each
draw's material, values and textures by content. A capture depends only on what was recorded, so two seams that draw
the same thing in different ways give equal captures.

`sl_capture_compare` compares two captures triangle by triangle within an `sl_capture_tolerance`, and gives the first
difference: its field, triangle, vertex and both draws. `SL_CAPTURE_IGNORE_*` flags leave out views, materials,
parameters, textures, colors, texture coordinates or normals. A capture leaves out particle sets, and counts the
frame's copies without capturing them. `sl_frame_label` labels the draws recorded after it, for example with the
address of the command that made them, so a difference points back to its source.

A port uses captures to prove a seam: it draws the same scene through its seam and through a reference program that
draws the original's display lists through the GX front end, and compares the two captures.

## The render development controls

With no window bound, a test sets what the video settings set through `sonar/dev/render.h`. While a window is bound
and followed, these return `SL_ERROR_BUSY` ([Hosts without a window](video-settings.md#hosts-without-a-window)).

| Function | Setting it stands for |
|---|---|
| `sl_render_set_specialized_shaders` | `sonar.video.specialized_shaders` |
| `sl_render_set_exact_materials` | `sonar.video.exact_materials` |
| `sl_render_set_smooth_text` | `sonar.video.smooth_text` |
| `sl_render_set_smooth_cutouts` | `sonar.video.smooth_cutouts` |
| `sl_render_set_samples` | `sonar.video.msaa` |
| `sl_render_set_scale` | `sonar.video.render_scale`, `sonar.video.supersampling` |
| `sl_render_set_dynamic_resolution` | `sonar.video.dynamic_resolution` |
| `sl_render_set_aspect` | `sonar.video.widescreen` |
| `sl_render_set_ui_scale` | `sonar.video.ui_scale` |
| `sl_render_set_post` | `sonar.video.antialiasing`, `upscale`, `sharpen`, `sharpness` |
| `sl_render_set_texture_packs`, `sl_render_set_mipmaps`, `sl_render_set_anisotropy`, `sl_render_set_lod_bias` | `sonar.video.texture_packs`, `mipmaps`, `anisotropy`, `lod_bias` |
| `sl_render_set_bloom`, `sl_render_set_ambient_occlusion` | `sonar.video.bloom`, `ambient_occlusion` |
| `sl_render_set_lighting` | `sonar.video.pixel_lighting`, `added_lights`, `made_normals` |
| `sl_render_set_shadows` | `sonar.video.shadows` |
| `sl_render_set_reflections` | `sonar.video.reflections` |
| `sl_render_set_hidden_classes` | `sonar.video.hidden_classes` |
| `sl_render_set_shader_wait` | none: a draw waits for its own shaders instead of drawing without them |
| `sl_render_set_draw_scale` | none: a fixed draw scale between whole render scales |
| `sl_render_wait_gpu` | none: waits for the GPU and gives its time |

`sl_render_present_resolved` presents and gives the blended frame it showed, with each transform's snap cause.
`SL_RENDER_MOTION_VECTORS` and `sl_render_read_motion` give the motion vectors the post chain reads.

## The frame-rate sweep

The sweep proves that the frame rate never changes the game. The port replays the same input in deterministic mode at
several present rates, such as 30, 60, 90, 120, 144, 240 and 360 Hz, and once with interpolation off, and checks that:

1. the state hash and the recorded frame's hash at each tick are the same at every rate;
2. at alpha 1 the presented frame is bit-identical to the recorded one;
3. nothing moves backward between presents except where it snaps;
4. every snap has the cause the port planned, never only one the library's checks found.

In callback mode, `sl_loop_desc.present_rate` presents at that rate in virtual time, and a rate of zero presents once
after each tick with interpolation off ([Loop modes](time-and-frames.md#loop-modes)). A game that owns its loop
can sweep with the present rate of a [measured run](#measured-runs) instead. `sl_render_present_resolved` gives each
present's snap causes, and a measured run counts the presents that went `backward`, the `snaps` by cause and the
`unexplained` ones ([Snapping](time-and-frames.md#snapping)).

## Measured runs

A measured run (`sonar/dev/measure.h`) times each frame on the GPU sink: the game's work, the render worker's
preparation, the present's own work and the GPU's. `sl_measure_open` turns on each material's own shaders and turns
GX's exact steps off, so the run draws what a player's does, and waits for the shaders the pipeline list names. The
game thread calls `sl_measure_frame` after each submit, and the main thread presents in `sl_measure_serve`, waiting
for the GPU after each present.

With a present rate in `sl_measure_desc`, each frame is presented at the display times that fall before the next
tick, at their alphas, all at once; the counts of `late`, `dropped`, `backward` and `snaps` in `sl_measure_stats`
then come from the same run every time. `sl_measure_get_stats` gives each time's count, total, median and maximum.

## Audio checks

- **The null sink** (`SL_AUDIO_SINK_NULL`) sends the mix only to `sl_audio_desc.capture_fn`, which receives each
  output frame's samples, so a test reads the audio in memory.
- **Manual pacing** (`SL_AUDIO_PACE_MANUAL`) runs audio frames only when the test calls `sl_audio_step`, so a test
  decides how much audio runs between its checks. The other pacings run frames on the audio thread or an os alarm
  ([Frames, pacing and threads](audio.md#frames-pacing-and-threads)).
- **The mix's statistics**, `sl_audio_get_mix_stats` in `sonar/dev/audio.h`, give the output frames, those with a
  sample at or above 1/256 of full scale, and an XXH3 hash of every output sample: a proof that a run played sound,
  and that it played the same sound as before.
- **A device test without a device** uses the device sink with `audio_driver = "dummy"`, which takes the output in
  real time and plays nothing.

There is no tool that compares a port's audio with Dolphin's: `sl-capture` runs Dolphin with no audio output.

## Performance budgets

A port sets its own budgets as tests of its own, from what the library counts:

- `sl_render_get_stats` gives the render module's counters: frames, problems, pipelines, draws and their calls and
  binds, host time preparing frames and waiting for them, and the GPU's waits. `draws_unspecialized` counts the draws
  of classic materials that the general shader drew while specialized shaders were on; a run whose pipeline list
  names its materials expects few. The general shader is a temporary fallback, not a mode to budget for.
- `sl_mem_thread_allocations` and `sl_mem_thread_reset` in `sonar/dev/alloc.h` count the calling thread's
  allocations through sonarlib's allocator, so a test proves that a tick allocates nothing there. Allocations through
  the host's `malloc` are not counted. `sl_mem_stats` gives the totals.
- A measured run gives the frame's times on the GPU sink, and [GPU time](#gpu-time) gives the GPU's work by pass.

Times depend on the host, so a budget test fails on time only on the machine it was set for; it prints its times
everywhere. A port that adds its play runs to a profile-guided build's training does so with `sonar_profile_training`
([Profile-guided builds](building.md#profile-guided-builds)).

### GPU time

`tools/gpu_timestamps/gpu_timestamps.py` in sonarlib's tree times a program's GPU work with a Vulkan layer that
sonarlib builds on Linux (`VK_LAYER_SONAR_gpu_timestamps`). It runs the program with SDL's offscreen video and dummy
audio, so nothing opens. Its `run`, `grid` and `scales` commands run the program at one size, over sizes, or over
render scales, and `analyze` reads the timings again. The program prints a line `fps N tick T` on its standard
error each second, or for `scales` a line holding `frames N` on its standard output. Run it with `python3 -I`;
`--help` after a command gives that command's options.

## The seam audit

A port calls GX only from its seam files and kits, and the game's code calls no kit. `sl-seam-audit` checks it: it
scans each translation unit of the port's compile commands, and each source file a unit includes, for the names and
headers of the categories in the port's policy, and reports each file the policy does not list, each call in a file
listed as `types`, and each entry no file needs any more. [The seam audit](porting.md#the-seam-audit) describes the
policy, its kinds and the report.

A port runs it as a test of its own build, so a new GX call outside a seam fails the build's tests. The tool installs
with the package's `Tools` component and is named `sonar::sl-seam-audit` both there and in a subdirectory build:

```cmake
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_test(NAME seam_audit
         COMMAND $<TARGET_FILE:sonar::sl-seam-audit> --policy ${PROJECT_SOURCE_DIR}/seam-policy.toml
                 --commands ${CMAKE_BINARY_DIR}/compile_commands.json --root ${PROJECT_SOURCE_DIR})
```

It exits with 0 when nothing is unlisted, called or stale, 1 otherwise and 2 on wrong arguments or an input it cannot
read.

## The format test

`sonar_add_format_test`, a CMake function of a build with sonarlib as a subdirectory, adds a test that every C and C++
file git tracks in the port's source directory is as clang-format writes it, by the port's `.clang-format`. Files
under `third_party/` and paths matching an `EXCLUDE` regular expression are left out, such as code kept as the
decompilation writes it:

```cmake
sonar_add_format_test(format EXCLUDE "^decomp/" "^override/")
```

Releases of clang-format lay some lines out differently, so the test checks with the major version in
`SONAR_CLANG_FORMAT_MAJOR`, 23 by default. Without that version, or outside a git checkout, the function adds no test
and says why at configure. `sonar_format_test_command` gives the test's command instead, for a port that registers its
tests its own way.

## sonarlib's own tests

This section is for contributors. Every test of sonarlib belongs to a tier, and a build runs the tiers named in
`SONAR_TEST_TIERS`. The `check-tests` target fails unless every registered test of those tiers ran and passed. No
tier skips: with its needs missing, the `dolphin` tier fails at configure and the oracle fails when it runs.

| Preset | Tiers | What they need and run |
|---|---|---|
| `dev` | `unit`, `synthetic` | Nothing: the modules' unit tests, the tools' tests, the saves example, and headless runs of generated scenes and sounds, among them the budgets, the frame-rate sweeps and the dump comparison |
| `gpu` | adds `gpu` | A GPU: the device, the material compiler, presents, blending, goldens, measured runs, windows, the overlay, the synthetic scenes, the examples that draw, and ray queries against a CPU tracer; some also on lavapipe |
| `corpus` | adds `corpus` | FIFO logs and Dolphin's pictures of them from games you own, in `SONAR_CORPUS_DIR`: the oracle |
| `dolphin` | `unit`, `synthetic`, `dolphin` | A build tree of Dolphin's tag 2609 in `SONAR_DOLPHIN_BUILD`: memory card files checked by Dolphin's own code |

The `asan`, `tsan` and `asan-gpu` presets add sanitizers, and `shared` builds `libsonar` and the examples on it, and
runs its package and binary interface tests and the saves example. Tests never open a window on the desktop.

Every change passes the `dev` preset, with no warnings, and `cmake --build --preset dev --target check-tests`, which
fails unless every registered test of an enabled tier ran and passed. A change to rendering or the GPU layer also
passes `gpu`, a change to threading `tsan`, and a change to the public headers, the exports or the install `shared`.

The oracle plays each FIFO log of the corpus through the GX front end into the GPU sink and compares the frames with
the pictures Dolphin's software renderer made of the same log, within 8 levels a channel on at most 1% of the pixels.
The corpus is never committed.

The synthetic scenes (`gpu_scenes`) draw generated scenes on the GPU sink and compare them with golden images that are
reviewed by eye; `SONAR_SCENES_UPDATE=1` writes new ones. Each scene is drawn with each material's own shaders and
checked to equal, byte for byte, what the general shader draws in GX's exact steps. That check exists while the
general shader does: it is an interpreter, which goes against the library's design, a temporary fallback planned for
removal together with `sonar.video.specialized_shaders`.
