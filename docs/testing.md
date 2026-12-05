# Testing a port

This page shows how a port tests itself on sonarlib: deterministic runs and replays, state hashes and dumps, frames
and state compared with the original in Dolphin, and the seam audit. The last section covers sonarlib's own tests.

Most of it uses the development API under `sonar/dev/`. That API is outside the version promise: any release may
change it, its headers are not installed, and `libsonar` does not export it, so a port uses it with sonarlib built as
a subdirectory. A player's build needs none of it. The development tools, `sl-replay`, `sl-capture`, `sl-symbols` and
`sl-dump-compare`, build with `SONAR_BUILD_TOOLS` and run from sonarlib's build tree. Each exits with 0 on success and
2 on wrong arguments, and `sl-capture` and `sl-dump-compare` exit with 1 when what they compare differs.

## Headless and deterministic runs

Deterministic mode (`sl_runtime_desc.deterministic`) makes time virtual: a wait moves time to its deadline at once,
so ticks and retraces depend only on the game's own waits, and a run goes as fast as the host can run it
([Deterministic and paced runs](time-and-frames.md#deterministic-and-paced-runs)).

The null render sink (`SL_RENDER_SINK_NULL`) needs no GPU. With `SL_RENDER_HASH_FRAMES` in `sl_render_desc.flags` it
hashes each frame, and `sl_render_frame_hash` gives the hash of the last one submitted, the same on every host. A test
also checks that `sl_render_get_stats` counts no `problems`. The GPU sink with a virtual window (`SL_WINDOW_VIRTUAL`)
draws what a player's window of that size draws and shows nothing on the desktop; `sl_window_read_pixels` reads the
image. The null audio sink (`SL_AUDIO_SINK_NULL`) needs no device.

With no window bound to the video settings, the GPU sink starts with specialized shaders off and in GX's exact steps,
so the general shader draws every material. A test that draws with no window turns each material's own shaders on
with `sl_render_set_specialized_shaders(1)`; goldens and measured runs do it themselves. `sonar/dev/render.h` has a
control like it for each video setting, and each returns `SL_ERROR_BUSY` while a window is bound.

A test that runs the port's own launch sets `SDL_VIDEO_DRIVER=offscreen` and `SDL_AUDIO_DRIVER=dummy`, so nothing
shows on the desktop or plays. SDL's offscreen video needs a Vulkan driver with headless surfaces, such as Mesa's
lavapipe.

## Input for tests

### Recordings

A recording holds the input a run saw, and replaying it gives the game the same input
([Recording and replay](windows-and-input.md#recording-and-replay)). A deterministic replay is a port's basic
regression test: its state and frame hashes stay the same until the game's code changes them.

`sl-replay build SCRIPT RECORDING` writes a recording from a script, for input no one played, and `sl-replay show`
prints one. After its directives, each line of a script is a retrace, a port, an action and how many retraces it
holds ([Replay scripts](file-formats.md#replay-scripts)):

```ini
# Press Start at retrace 60 for two retraces, then hold the stick right.
ticks 600
ports 1
0 0 connect
60 0 press start 2
120 0 move stick-x=127 30
```

### Device scripts

A device script works the host's devices instead: gamepads and keyboards plugged in and pressed through the port's
bindings, settings changed and the window resized or closed, each at a retrace of a deterministic run
([Device scripts](file-formats.md#device-scripts)). The test loads it with `sl_input_script_load` on the main thread,
after `sl_input_init` and before the runtime starts. While it is loaded, a window adds no host device.

```c
static const char script[] =
    "0 0 add gamepad\n"
    "60 0 press start\n"
    "62 0 release start\n"
    "120 set sonar.video.render_scale=2\n"
    "600 close\n";

const sl_input_script_desc desc = {script, sizeof script - 1, {60000, 1001}};
sl_input_script_error error;
if (sl_input_script_load(&desc, &error) != SL_OK)
    fprintf(stderr, "line %u: %s\n", (unsigned)error.line, error.message);
```

## State hashes

A state hash finds the first tick at which two runs differ. The port registers each structure of the game's state
once, as bytes or through a function of its own, and at each tick boundary sonarlib hashes them in order
(`sonar/dev/state.h`):

```c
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

The hash at tick `n` is of the state the game left at the end of tick `n - 1`, taken while no game thread runs. A
structure hashed as bytes includes its padding and pointers, which can differ between runs; a function leaves them
out.

## State dumps

A state dump names the variable where two runs part. `sl_dump_request` writes one at the boundary that begins a given
tick, so it holds the same state as that tick's hash. A dump holds the executable's writable data, every arena and
each game thread's stack range. Dumps work only for executables on ELF hosts.

```c
const sl_dump_desc dump = {"user:dumps/tick600.sldump", 600};
sl_dump_request(&dump); /* written when tick 600 begins */
```

`sonar_add_symbol_manifest(my_port)` writes the build's symbols beside the target after each build, and
`sl-dump-compare` reads two dumps with that manifest and names each variable that differs. Pointers compare by what
they point to, so runs loaded at different addresses compare equal when their state is.

```sh
sl-dump-compare --symbols build/my_port.slsym run_a/tick600.sldump run_b/tick600.sldump
```

## Frames compared with Dolphin

A port's goldens are its frames at named scenes, compared with the original's frames at the same scenes in Dolphin.
The game's own variables pick the frames, so the two runs need not take the same time to reach them. A scenes file
names each scene by the values the game's variables hold at its frame, in hexadecimal; `port:` and `ref:` limit a key
to one side:

```ini
title     mode=1
field     mode=3 room=c
pause     mode=3 room=c ref:pause_flag=1 port:paused=1
```

`sl-capture dolphin` runs Dolphin headless with fixed settings and enhancements off, reads the game's variables
through Dolphin's MemoryWatcher at the console's addresses, and writes each scene's frame as a PNG. `--frame` names a
value that changes once a frame, and `--lag N` reads each frame's keys at the change N frames earlier:

```sh
sl-capture dolphin --dolphin /opt/dolphin/dolphin-emu-nogui --boot game.iso --scenes scenes.txt \
    --cache ~/.cache/my_port/ref --frame 80401230 --lag 1 \
    --watch mode=80401240 --watch room="80401250 1C" --watch pause_flag=80401260
```

The port opens the goldens with the same scenes file after `sl_render_init` on the GPU sink, serves them on the main
thread, and hands each frame's keys over on the game thread after it submits the frame:

```c
sl_goldens_open("scenes.txt", "port_frames");          /* main thread */
sl_result result = sl_goldens_serve();                 /* returns once every scene is written */
sl_goldens_close();

const sl_goldens_key keys[] = {{"mode", g_mode}, {"room", g_room}, {"paused", g_paused}};
const sl_goldens_rect shown = {0, 0, 640, 448};
sl_goldens_frame(keys, 3, &shown);                     /* game thread, after each sl_frame_submit */
```

A goldens run draws with each material's own shaders, in GX's exact steps, with enhancements off. With
`sl_goldens_display` it draws into a virtual window of a chosen size instead, whose settings it then follows.
`sl-capture compare --reference DIR --port DIR --scenes FILE` then fails a scene when more than 1% of its pixels differ
by more than 16 in any channel. For a display wider than the console's, `--added` compares the middle of the frame,
`--port-reference` compares with another run of the port instead of Dolphin, and `--region` compares only named
rectangles, anchored as the game's HUD is. `compare` refuses the frames of a run above render scale 1.

## State traced in Dolphin

`sl-capture trace` plays a port's presses into the original in Dolphin and reads the same game values from both, tick
by tick, so the first tick where the port's game parts from the console's names the value and both sides of it. Both
sides are lined up on the game's own tick counter, never on time, so a port that loads at once and a console that
shows a load screen still agree on the tick each press is read at.

The port writes its side as a table: a header of names, the tick's first, then one row of hexadecimal values a game
tick, written at the tick boundary (`sl_state_listen`). Its `pad` and `pad_c` columns are the words of the game's
`PADStatus` for port 0 as the game read them, which `--pad` plays into Dolphin's first port through its Pipes
controller. The watches file names the same values at the console's addresses.

```sh
sl-capture trace --dolphin /usr/bin/dolphin-emu --boot game.iso --out dolphin_trace \
    --watches state.watch --pad port_trace.tsv
sl-capture compare-trace --reference dolphin_trace/trace.tsv --port port_trace.tsv
```

`compare-trace` prints the first tick at which each column differs, with both values. `sl-capture`'s Dolphin and trace
parts are POSIX-only.

## Frame captures

A frame capture compares what two recorders drew, not their pixels. With `SL_RENDER_CAPTURE_FRAMES` in
`sl_render_desc.flags`, `sl_capture_take` gives each submitted frame's draws as triangles in clip space, with their
materials, values and textures by content. `sl_capture_compare` compares two captures triangle by triangle within a
tolerance and gives the first difference, and `sl_frame_label` labels the draws recorded after it, so a difference
points back to its source. Two seams that draw the same thing in different ways give equal captures, so a port proves
a seam by drawing the same scene through it and through a reference program on the GX front end.

## Frame rates, measured runs and budgets

The frame-rate sweep proves that the display rate never changes the game. The port replays the same input in
deterministic mode at several present rates, and once with interpolation off, and checks that the state and frame
hashes at each tick are the same at every rate, that at alpha 1 the presented frame is the recorded one, and that
nothing moves backward between presents except where the port planned a snap. In callback mode
`sl_loop_desc.present_rate` presents at a rate in virtual time; `sl_render_present_resolved` gives each present's snap
causes.

A measured run (`sonar/dev/measure.h`) times each frame on the GPU sink: the game's work, the preparation, the present
and the GPU. The game thread calls `sl_measure_frame` after each submit and the main thread presents in
`sl_measure_serve`; `sl_measure_get_stats` gives each time's median and maximum. With a present rate in the desc, the
counts of late, dropped and backward presents come out the same every run.

A port sets its own budgets as tests. `sl_render_get_stats` counts draws, pipelines and waits, and
`draws_unspecialized` the draws the general shader made while specialized shaders were on, which a run with a pipeline
list expects few of. `sl_mem_thread_allocations` in `sonar/dev/alloc.h` proves that a tick allocates nothing through
sonarlib's allocator. Times depend on the host, so a budget fails on time only on the machine it was set for. On Linux,
`tools/gpu_timestamps/gpu_timestamps.py` times a program's GPU work by pass with a Vulkan layer sonarlib builds.

For audio, the null sink sends the mix to `sl_audio_desc.capture_fn`, manual pacing (`SL_AUDIO_PACE_MANUAL`) runs
audio frames only when the test calls `sl_audio_step`, and `sl_audio_get_mix_stats` hashes every output sample. No tool
compares a port's audio with Dolphin's.

## The seam audit

A port calls GX only from its seam files and kits, and the game's code calls no kit. `sl-seam-audit` checks it: it
scans each unit of the port's compile commands, and the files they include, for the names and headers its policy
lists, and reports each file the policy does not list and each entry no file needs any more
([The seam audit](porting.md#the-seam-audit)). It installs with the package's `Tools` component, and a port runs it as
a test of its own build:

```cmake
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_test(NAME seam_audit
         COMMAND $<TARGET_FILE:sonar::sl-seam-audit> --policy ${PROJECT_SOURCE_DIR}/seam-policy.toml
                 --commands ${CMAKE_BINARY_DIR}/compile_commands.json --root ${PROJECT_SOURCE_DIR})
```

`sonar_add_format_test(format EXCLUDE "^decomp/" "^override/")`, with sonarlib as a subdirectory, adds a test that the
port's tracked C and C++ files are as clang-format writes them, with the major version in `SONAR_CLANG_FORMAT_MAJOR`;
without that version it adds no test.

## The GX front end

The GX front end, `sonar::gx_frontend` (`sonar/dev/gx_frontend.h`), records frames from GX command streams, such as
Dolphin's FIFO logs. It is the reference of sonarlib's own tests, and a port may use it the same way, in a reference
program for frame captures. It is scaffolding, not a way to port: no core module, kit or format uses it, and a port
never links it, even to boot ([The GX front end](porting.md#the-gx-front-end)).

## sonarlib's own tests

Every test belongs to a tier, and a build runs the tiers in `SONAR_TEST_TIERS`. No tier skips: with its needs
missing, a tier fails. The `check-tests` target fails unless every registered test of the enabled tiers ran and passed.

| Preset | Tiers | What they need and run |
|---|---|---|
| `dev` | `unit`, `synthetic` | Nothing: unit tests, tool tests, and headless runs of generated scenes and sounds |
| `gpu` | adds `gpu` | A GPU: the device, the material compiler, presents, goldens, windows, the overlay and the synthetic scenes |
| `corpus` | adds `corpus` | FIFO logs and Dolphin's pictures of them from games you own, in `SONAR_CORPUS_DIR`: the oracle |
| `dolphin` | `unit`, `synthetic`, `dolphin` | A build of Dolphin's tag 2609 in `SONAR_DOLPHIN_BUILD`: card files checked by Dolphin's own code |

`asan`, `tsan` and `asan-gpu` add sanitizers, and `shared` tests `libsonar`, its package and its binary interface.
Every change passes `dev` with no warnings and the `check-tests` target; a change to rendering also passes `gpu`, to
threading `tsan`, and to the public headers or the install `shared`. Tests never open a window on the desktop.

The oracle plays each FIFO log of the corpus through the GX front end into the GPU sink and compares the frames with
Dolphin's software renderer's pictures of the same log. The corpus is never committed. The synthetic scenes
(`gpu_scenes`) compare generated scenes with golden images reviewed by eye, and check that each material's own shaders
draw what the general shader draws in GX's exact steps, byte for byte; `SONAR_SCENES_UPDATE=1` writes new goldens.
