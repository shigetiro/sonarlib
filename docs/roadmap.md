# Roadmap

Each milestone has exit criteria that a test or a measurement can check. A milestone is done when its criteria pass in CI, not when its code exists. Criteria that need a game run on private runners, with the developer's own copy built and imported as a player would ([porting-model.md](porting-model.md)); public CI runs the library's unit and synthetic tests. M1 and M2 can proceed in parallel; M3 depends on M2.

## Order of risk

The order puts the riskiest unknowns first:

1. **Can a native material model reproduce TEV content exactly?** Answered by M3's FIFO-log oracle, before any port exists.
2. **Does interpolation hold up on real game content?** Answered by M4 on synthetic scenes, then by the first port.
3. **How much port work do 64-bit and endianness need?** Answered by the first port. It may start as a 32-bit build.
4. **Do compiled middleware models draw exactly what the middleware drew?** Answered by M6's emu64 differential test, before any merging ([decisions.md](decisions.md) D43, R21).

## How a step is built

A milestone with a step table is built one step at a time, by a person or an agent, the same way each time:

- **Spec first.** A step's spec is its row and the text its row points to. It names the files the step adds or changes, the public declarations as they will be written, what each does, the tests by name and tier with their cases, what the step leaves out, and the documents that change with it. A step is not started while any of these is open.
- **Only the spec.** A step builds what its spec names and nothing else: no other API, option, file, test, fallback or generalization, and no change outside its files beyond the calls that use what it adds. Anything else worth doing is written down for a later step.
- **A gap stops the step.** Where the spec is silent, or the code it builds on is not as the spec says, the step stops until the spec is settled in its own document, and goes on from the settled text. A guess is never built.
- **Done is proved.** The step's proof passes along with every earlier test: `check-tests` on the `dev` preset (`cmake --preset dev`, `cmake --build --preset dev --target check-tests`); also on `gpu` when the step changes GPU code, and on `asan-gpu` when it changes the GPU sink or device; a `ci-clang` build without warnings; and `clang-format` leaving its files as they are. A frame hash or golden changes only where the spec says it will, and each change is looked at before it is committed.
- **Reviewed against the spec.** Before a commit, the diff is read against the spec: what the spec does not ask for comes out, and what it asks for and is missing goes in.
- **Docs follow the code.** In the same commit, the documents describe what the step built as it is, not as planned.

## M0: Foundation

- Repository layout, CMake presets, and CI on Linux, Windows and macOS.
- `base`: allocators, containers, hashing, math, endian, logging, jobs.
- The test-tier registration and the guard against tests that are registered but never run.
- Hygiene checks for committed files.

**Exit:** an empty library and its unit tests build and pass on all three platforms with Clang, GCC and MSVC.

## M1: Runtime and platform

- Window and display handling.
- The tick clock: rational rates, rate changes, catch-up limit. The retrace clock.
- Pacing modes.
- Input: devices, profiles, per-tick and per-retrace partitioning, removal, rumble, recording and replay.
- Virtual file system, settings and logging.
- The save store ([decisions.md](decisions.md) D36): sections, atomic writes, backups, migrations, and the in-memory store for deterministic mode.
- The console CPU model: token, interrupt context, message queues, alarms.
- Calendar, system settings and reset ([platform.md](platform.md)).
- Arenas with heap high-water marks and guards.
- The null render sink.
- The overlay: settings, statistics, the save manager.
- Deterministic mode: virtual time for the time base, alarms, interrupts and read completions.
- Game threads as host threads under the token ([decisions.md](decisions.md) D33).
- State dumps ([decisions.md](decisions.md) D31): the game's global data and arena written at a chosen tick, and a tool that compares two dumps by symbol.
- An example program that simulates at 30 Hz.

**Exit:**

- The example passes the frame-rate sweep's simulation-identity requirement at every rate.
- Input replay is deterministic across rates, and across hosts in deterministic mode.
- CPU-model tests cover priority handoff, interrupt exclusion and alarm timing.
- A divergence planted in the example program is reported by the name of the variable that differs.

## M2: GPU layer

- The RHI, with the `sdlgpu` and `gl` backends.
- The shader toolchain (HLSL to SPIR-V, DXIL, MSL, GLSL and ESSL).
- The pipeline cache.
- Virtual-display rendering.

**Exit:**

- Basic synthetic scenes render identically, within tolerance, on Vulkan, D3D12, Metal, GL 3.3 and GLES 3.0.
- Headless CI renders on Mesa's software Vulkan and GL drivers.

## M3: Classic materials and GX formats

- `formats/gx`:
  - texture decoders and transcoders, for every format and palette mode;
  - display-list decoding and de-indexing;
  - materials from register state;
  - the `.dff` reader.
- `gx-frontend`, the transitional GX front end.
- `tools/capture` for FIFO logs; `tools/import`, the import framework; the shader bake.
- Classic materials: specialized variants and the ubershader.
- The FIFO-log oracle and the synthetic scene suite.

**Exit:**

- Every synthetic scene matches its golden on every backend.
- At least 10 private-corpus FIFO logs pass at oracle thresholds on `sdlgpu`, covering Twilight Princess, Melee and Animal Crossing scenes that use copies, indirect texturing and fog.

## M4: Presentation

- Retained-frame interpolation: identity, decomposition, snapping, hierarchies, immediate vertices, particles, parameters.
- State-sampling presentation.
- Render scale, with copies that scale.
- The 2D layer with anchors, and widescreen.
- Upscalers, sharpening and anti-aliasing.
- Motion vectors.
- Render-list preparation on workers, and batching of order-independent draws ([decisions.md](decisions.md) D32).

**Exit:**

- All four frame-rate sweep requirements pass on animated synthetic scenes, including camera cuts, teleports and rate changes.
- The CPU and allocation budgets in [validation.md](validation.md) are met.

## M5: Audio

- Device and mixer.
- The voice engine.
- ADPCM and stream codecs.
- Effects.
- The audio frame callback in interrupt context.
- The null audio sink.

**Exit:** the audio tests in [validation.md](validation.md) pass, with the effects checked against models of the SDK's effect library. The comparisons with Dolphin's low-level DSP emulation wait for the first port whose decompilation has its audio modules: voices and the mix, the Dolby Pro Logic II rear encoding, and the effects against the decompiled library's own output.

## M6: First port, Animal Crossing

Animal Crossing is the first test platform ([decisions.md](decisions.md) D21). Almost all of its 3D drawing passes through one file, emu64, so its seam is the smallest of the measured decompilations. It ticks once per retrace, at the video rate, so interpolation matters only for displays faster than the console's. It also starts `kits/jsys`, because the game uses JSystem's 2D, kernel and utility libraries.

Work:

- **Build:** the bring-your-own build ([porting-model.md](porting-model.md)): disc verification for the supported revisions, `formats/disc`, extraction of the data linked into the executable, import and the shader bake. `foresta.rel` linked statically.
- **`kits/emu64`:** a native replacement for emu64, Animal Crossing's F3DEX2 interpreter: static display lists compiled into core models, each frame's lists recorded as instances of them, and materials built from combine modes ([decisions.md](decisions.md) D43).
- **Retained models in core:** skinning on the GPU, models and instances, depth offsets, normal matrices and merging ([rendering.md](rendering.md), Retained models). They are generic: J3D, HSD, Ninja and grlib use the same path.
- **`kits/jsys`, first part:** J2D, JKR and JUT, as Animal Crossing uses them.
- **`kits/dolphin_os`:** the SDK's OS objects on core `os` ([decisions.md](decisions.md) D41), under libultra's threads, message queues and timers and JSystem's `JKRThread`.
- **`kits/vi` and `kits/pad`:** the SDK's video and pad libraries on the retrace clock and `input`, for any GameCube port ([decisions.md](decisions.md) D44). Animal Crossing's libultra reaches retraces and pads only through them, so it needs no kit of its own. The other direct SDK calls outside OS in about 30 game files become Portability edits ([porting-model.md](porting-model.md)).
- **Interpolation:** owner markers at `Actor_draw`, plus the compiled models' identity: each instance by its owner and place among the owner's instances, each transform by its owner and matrix address.
- **Tick rate:** one tick per retrace. `SetGameFrame` maps to `sl_clock_set_retraces_per_tick`; the game only ever sets 1, since the path that sets 3 is never reached.
- **Pointers and types:** `Gfx` widening, `sonar/legacy_types.h`, and per-unit `char` signedness ([porting-model.md](porting-model.md)).
- **Audio:** `kits/jaudio`, first part: the DSP microcode of `jaudio_NES` rendered on the host, its frames played through the audio interface's stream voices. The CPU mixes (`rspsim.c`, `emusound.c`) through stream voices.
- **Resolution and widescreen:** any window size and aspect ratio, 4:3, 16:9, ultrawide and every size between. The display's aspect follows the window: a window dragged or resized, moved to a display of another pixel density, or switched to fullscreen lays out again from the next present, with no setting changed, its 3D views widened to it with their vertical field of view kept. A `sonar.*` setting turns it off: the game keeps its original 4:3 at any window size, pillarboxed, as the console showed it.
- **Menu and HUD scaling:** at any resolution and aspect, menus, text and HUD keep their places relative to the display's edges and center, through the 2D layer's anchors, and scale apart from the 3D view. They move to their places from the same present as the window's change. A UI-scale setting sizes them, and on an ultrawide display a safe area, 16:9 by default, keeps the items anchored to an edge within reach. The behavior is the library's, the same for any game: a kit sets the anchors of its middleware's 2D, and a port marks only the elements its game draws otherwise ([rendering.md](rendering.md), Logical coordinates, resolution and widescreen). The widescreen setting's off switch puts every element back at its original 4:3 place.
- **Upscaling, supersampling and dynamic resolution:** every upscaler and anti-aliasing mode sonarlib has, supersampling among them, tried in the port and switched at runtime from the settings menus, and dynamic resolution, which holds a GPU frame-time target through them.
- **Every capability:** each feature in [capabilities.md](capabilities.md) that applies to the game shown working in the port, or listed with the reason it does not apply.
- **Platform:** the loop hookup; `padmgr`'s retrace loop on the retrace clock, with rumble; the real calendar; reset through `sl_os_reset`; heap scale factors.
- **Saves:** `kits/card` and `formats/card`. The game's card code is kept, and kits/card's views convert its files at the card, so saves import from and export to Dolphin.
- **Seam files:** the EFB copy sites in `m_play.c`.
- **Culling hook:** in `Actor_info_draw_actor`'s cull check, returning the game's result and the drawing result ([decisions.md](decisions.md) D40), so widescreen leaves simulation unchanged.
- **Tools:** `tools/seam-audit`, `tools/schema`, the contraction audit, sanitizer replays, Dolphin traces, the save converter.
- **Scope:** the NES emulator is out of scope until its assembly is converted. Until then the NES furniture stays in the game, and using one shows a message from the port instead of starting the emulator, as a Change. No Game Boy Advance is ever connected, so the game takes its own path for a missing one; island and e-Reader features are unavailable unless the port adds another way in, as a Change.

The port may start as a 32-bit build and then move to 64-bit.

**The GX front end is a test reference only.** The emu64 differential test draws the original emu64 through it. M6 is done only when every draw reaches core through validated kits and the port's build links no front end.

### Steps

The rendering path is built in this order, each step as [How a step is built](#how-a-step-is-built) says, and the next starts once its proof passes. Correctness comes before speed: merging starts only when Dolphin goldens exist, so each merging step is proved by leaving them, the frame hash and the pixels unchanged.

| Step | Work | Proof |
|---|---|---|
| 1 (done) | `kits/emu64`'s materials: one object takes emu64's state commands and gives each draw a cached material, its combiner values and its textures | `kit_emu64` and `core_material_cache` |
| 2a (done) | Rigid skinning on the GPU sink: one joint a vertex | `gpu_render`: skinned meshes read back as the same vertices drawn rigidly by each joint, at both ticks and blended, batched, lit and with motion vectors |
| 2b (done) | Models and instances in core | `core_render`: an instance gives the draws its sections give recorded one by one, and its draws match across ticks in any recording order |
| 2c (done) | A material's depth offset | `gpu_render`: an offset decides the depth test between equal depths |
| 2d (done) | Normal matrices | `gpu_render`: a draw lit through a normal matrix unlike its transform's equals the CPU's lighting through that matrix |
| 3 (done) | emu64's draw state: tiles from the tile commands, N64 texels, texture matrices and generators, decal offsets | `kit_emu64`, against emu64's handlers worked by hand |
| 4a (done) | emu64's compiler: a display list into a program of operations and models | `kit_emu64` on hand-built lists, against emu64's handlers worked by hand |
| 4b (done) | emu64's replay: a task run through programs, giving instances, CPU draws, rectangles and views | `kit_emu64` on hand-built lists, against emu64's load-time math worked by hand |
| 5 (done) | emu64's recorder: each frame's lists as instances, transforms, normal matrices, lights, views and frame meshes | `kit_emu64` on the null sink: a scene at two ticks keeps every identity and snaps nothing, its lighting equals emu64's, and its frame hash is fixed |
| 6a (done) | emu64's entry points on the kit: a task recorded into a frame, static ranges, writes, refreshes, forgotten owners and stats | `kit_emu64` on the null sink |
| 6b (done) | Packages: `tools/schema`'s converters, `tools/import`'s framework, and packages mounted through `fs` | Synthetic tests: a schema's structures converted and widened field by field, an import repeated to the same package bytes, a package mounted, read and refused at another importer version |
| 6c (done) | Animal Crossing's importer, for the data Town's first frame loads | An import from a verified disc twice gives the same packages, and each converted structure equals the disc's read in the console's byte order, field by field |
| 6d (done) | `kits/vi` and `kits/pad`: the SDK's video and pad libraries on the runtime's retrace clock and `input`, for any GameCube port | `kit_vi` and `kit_pad` in deterministic mode: retrace waits, counts and callbacks at each virtual retrace, reads sampled at their deadlines, the motor reaching rumble |
| 6e (done) | Time while every game thread waits: in deterministic mode, retraces and ticks go on while the tick thread is blocked in `os` and no other game thread can run | `runtime_os`: a tick thread asleep across retraces sees them fire, ticks begin and its sleep end at its time, in one order run after run |
| 6f (done) | The port's program to play's first frame: its 64-bit edits on that path, the glue, the SDK's GX units on a discarded sink, and the loop, with emu64's entry points doing nothing | Headless and deterministic, the program reaches play's first frame and prints the same counts run after run |
| 6g (done) | emu64 on the kit: the glue behind emu64's entry points, owners and markers | Town's first frame, headless, with a frame hash fixed across runs |
| 6h (done) | The GX seam: the SDK's GX units feeding the GX front end for the files `seam-policy.toml` lists; `tools/seam-audit` | Their draws recorded beside the kit's, the frame hash fixed; the seam audit's first counts |
| 6i (done) | Frame captures: a submitted frame flattened into triangles with their evaluated vertices, materials and textures by content, and two captures compared | Synthetic tests: a skinned, lit, generated draw agrees with the same triangles baked, a difference is named by triangle, vertex and field, and the GX front end agrees with the same scene recorded natively |
| 6j (done) | The emu64 differential test | The kit and the original emu64 through the GX front end agree at each tick the test runs |
| 6k (done) | A window: retraces on time in normal mode while the tick thread waits in `os`, the game's main on a game thread of its own, and `ac_port --window` | `runtime_os` in normal mode; `ac_port_play` unchanged; `ac_port_window` on a headless window |
| 6l (done) | The game's sound: jaudio_NES's sequenced engine on the host in every run, from an `audiorom.img` whose banks `kits/jaudio` lays out for the host at import | The kit's and the mix statistics' unit tests; the import test field by field; headless, the sound's counts and hash the same run after run; `ac_port_window` hears the title's music; the AI/DSP glue's tests unchanged |
| 6m (done) | The boot jingle: JAudio1's banks and wave sets (IBNK, WSYS), which other GameCube games share, converted by sonarlib | The jingle's converted structures equal the console's field by field; `--window` plays it at boot |
| 6n (done) | The first port goldens: `sl-capture` runs Dolphin on the player's disc and compares, `sonar/goldens.h` writes a port's frames for scenes keyed by the game's state, and the fade's byte order is the console's | `ac_port_goldens`: the logo's fade-in, hold and fade-out and the title demo to play's 80th frame against Dolphin at 1x with enhancements off, every scene within 0.44%; `tools_capture`, `gpu_goldens` |
| 7a (done) | Draw counts in `sl_render_stats`: the draws, draw calls, bindings and uniform pushes the GPU sink encodes at each present | `gpu_render` against counts worked by hand: in order and batched, past a push's instances, indexed, textured, skinned in two views, two passes, a present repeated and the 2D layer without a window; `core_render` on the null sink; `gpu_window` for the 2D layer in a window; `gpu_render_budget` prints and checks them; every frame hash, pixel and golden unchanged |
| 7b (done) | The port's measured run: CPU time per tick and per present with the counts, and a run whose every frame the console's emu64 draws through the GX front end, in the same build | Both deterministic, their counts the same run after run; the reference run passes the goldens; the first numbers, the baseline for 7c to 7g, in the port's notes |
| 7c (done) | Shared mesh buffers: retained meshes of one stride and index size in shared device buffers, drawn from their base vertex | The frame hash, the goldens and a GPU readback unchanged; `buffer_binds` fall. `gpu_render_budget` and 7b's runs measured against the step before and against the GX front end drawing the original emu64, in the same build |
| 7d (done) | Per-draw values in storage buffers: transforms, colors, combiner values and texture matrices, read by instance | As 7c; `uniform_pushes` fall |
| 7e (done) | Presents in flight and GPU time: at most three presents the GPU has not finished, the preparation's copies in one submit, and measured runs timing each present's GPU work | As 7c, with each present's GPU time; the kit's preparation measured against 7c's and 7d's |
| 7f (done) | The combiner's GPU cost: its fragment shader reads no array at an index known only when it runs, so the stages' values stay in registers | As 7c; the measured runs' GPU time falls |
| 7g (done) | Indirect draws: neighbors with one pipeline and textures, in recorded order or batched, drawn by one indirect call | As 7c; `draw_calls` fall |
| 7h (done) | Uploads in the present's command buffer: new textures and meshes staged, and copied at the start of the next command buffer through one kept transfer buffer | As 7c; the kit's longest tick in the measured runs falls |
| 8 (dropped) | Compiling at import: the static lists compiled into the imported data | Dropped after 7h: the lists compile at first use (below) |
| 9a (done) | A frame's time at its submit, and measured runs at a display's rate: each frame presented at each of the display's times in its tick, at the clock's alpha, with the presents, holds, late and dropped frames and the snaps by cause counted | `core_render` and `gpu_measure`; `ac_port_measure` at 144 Hz and 360 Hz with no present held or backward and the simulation unchanged; the snaps' first numbers, the baseline for 9b, in the port's notes |
| 9b (done) | Animal Crossing's identity and marks: parts, owners inside an actor's owner, for what one actor draws many of (the weather's particles, the effects, the field's blocks, the bg items, the logo's layers); owners for the actors in the game's static tables; texture matrices in their owner's ids; `sl_owner_snap`; wraps, first moves and scene changes marked; a snap distance for the transforms that place draws in perspective views; and `--window` at the clock's alpha | Zero unexplained snaps in the measured runs at no rate, 144 Hz and 360 Hz, with nothing unowned or stray; the goldens unchanged |
| 9c1 (done) | The window followed: the main target's aspect and render scale following the bound window live, through resizes, drags, fullscreen and pixel density; `sonar.video.widescreen`, the off switch back to the original 4:3, and `sonar.video.render_scale`; `sl_window_set_size`; the port's `--resize` | A virtual window and an offscreen SDL window resized between 4:3, 16:9 and 21:9, the main target following from the next present; the town replay in a window resized between them, its replay line and state hashes (9f3b) the headless run's; the goldens unchanged |
| 9c2 | The 3D views widened: kits' anchors for their views, the port's for HUD it draws in 3D views, and the widescreen goldens | Goldens at 16:9 and 21:9; with widescreen off in a 16:9 window, the 1x goldens' frames; the 1x goldens' frames unchanged |
| 9c3 | The culling hook ([decisions.md](decisions.md) D40): objects at the widened edges drawn, with the game's own cull results unchanged | Goldens at 16:9 and 21:9 with the edges drawn; the town replay's state hashes and simulation lines unchanged with widescreen on and off |
| 9d | Menu and HUD scaling: the 2D layer's anchors at any resolution and aspect, placed again as the window changes, the UI scale, the ultrawide safe area and their settings, generic in the library and set by kits for their middleware | Goldens at 16:9 and 21:9, at two UI scales, with the safe area on and off; with widescreen off, every element at its 4:3 place |
| 9e | Upscaling, anti-aliasing and dynamic resolution: every upscaler and anti-aliasing mode, supersampling among them, switched at runtime from the settings menus, and dynamic resolution through them | A golden at each tier, supersampling's among them; dynamic resolution holding its target on a measured run |
| 9f0 (done) | The port's known faults: jaudio's DVD queue, two display lists that end in the next list, the field's part ids, `forest_1st.arc`'s other message tables, `forest_2nd.arc`'s `fgnpcdata.bin` and its house walls and floors | A new game to tick 24000 with nothing refused or stray, and the title left idle to tick 7200; the tables, `fgnpcdata.bin` and the 71 walls and 71 floors checked against the disc; a package of the old importer refused; the goldens unchanged |
| 9f1 (done) | Replay scripts and the town replay, headless: `sl-replay`, which builds a recording from a script of a controller's presses and moves, the profiles' control names, and the port's `--replay` | `tools_replay` against recordings worked by hand and replayed through the input module; the town replay, a new game from the title's Start into the town, the same line twice and with `--validate`, with nothing refused or stray; the goldens unchanged |
| 9f2a (done) | Deterministic windows: virtual time paced by the host clock, frames timed on the runtime's clock, and the port's `--replay` under `--window`, deterministic and paced unless `--unpaced` | `core_runtime`'s paced cases on a host clock of the test's own; the town replay in `--window` offscreen, unpaced, to the headless replay's lines; a short replay paced, to its headless line in no less than its ticks' time; the goldens unchanged |
| 9f2b (done) | Recording live input: a device script for tests, the port's `--record` under `--window`, recordings that carry their start (the program, the packages, the calendar, the settings, the port's data), settings changed with their tick, and the clock offset changed at a tick | A recording made in `--window` offscreen from a device script replays headless and in `--window` to the recording run's line; settings changed during it apply at their ticks in the replay |
| 9f2c (done) | Saves in replays: recordings that carry the saves, replays on a memory store seeded from them, a recording that ends when the window closes, the card's busy result as a dispatch point, and the port's save faults (`famicom.arc`'s icon headers, the town file's palette over-read) | A town saved in `--window` loads after a restart; the save's recording replays headless to the same line and the same card files |
| 9f3a (done) | Interpolation off: `sonar.video.interpolation`, a library setting that turns a window's interpolation off, and `sl_window_alpha`, a port's alpha by the setting | With the setting off, a window presents each frame once, at alpha 1, bit-identical to the frame, and nothing between; the title replay in a window with the setting off gives its headless line |
| 9f3b (done) | State hashes and dumps: `sl_state_add` and a hash of the registered state at each tick boundary, the port's registrations, `--state-hashes`, `--dump`, `--dump-tick` and a symbol manifest, and `--measure` with `--replay` | The town replay's state hashes the same headless, in a window uncapped and with interpolation off, and over its first 3000 ticks measured at 144 Hz and 360 Hz; a planted change found at its tick and named by its variable |
| 9f4 | The identity and marks 9b leaves to the replay: view ids, camera cuts and turns past 90° in a tick, the other pools, texture-scroll wraps, lights kept apart where the game's light list changes, and a per-view snap distance when a port needs one; the town replay extended | The sweep at 144 Hz and 360 Hz on the town replay, with zero unexplained snaps and nothing stray |
| 10 | J2D through `kits/jsys`, `m_play`'s EFB copies, the last direct GX calls | The seam audit counts no front-end uses; goldens unchanged |
| 11a (done) | The player's platform: the window system routes the overlay's input, settings that persist for the window's mode and pacing, the volume and rumble strength, F11 and Alt+Return, and `--window` with the player's directories, a settings file, `--set` and the overlay on F1 | `core_window`, `core_audio_device` and input's cases on the dummy drivers; `gpu_render`'s pipeline list written while the sink runs; `ac_port_window`'s settings round trip, unchanged settings, pipeline list, bad assignments and broken file; the goldens unchanged |
| 11b (done) | Card files in the console's bytes: `kits/card`'s views, which give the game a file in the host's layout, and the sl-schema converters they are written with | `kit_card` on a view worked by hand; `tools_schema` against bytes worked by hand; the port unchanged |
| 11c (done) | Animal Crossing's saves: its card code kept, a card in each slot by setting in the player's saves, views of its files that carry their checksums, and its banners | Each of its files converted both ways equals the console's bytes field by field, its checksums valid in both; headless runs and the goldens unchanged |
| 11d (done) | Moving saves between the port and Dolphin: `sl-card` and a store API in `kits/card`, for GCI files and card images | A Dolphin card image and GCI folder imported and their files extracted byte for byte; images exported from the port valid in Dolphin with the same files; an export of an export the same bytes |

Steps 2a to 7h, 9a, 9b, 9f0, 9f1, 9f2a, 9f2b, 9f2c, 9f3a, 9f3b and 11a to 11d are specified in [Step specs](#step-specs) below. Steps 9c to 9e, 9f4 and 10 are specified the same way, each in a document change of its own, before they start; until then their rows say only what they must prove. Steps 11a to 11d are built after 9b and before 9c ([Steps 11a to 11d](#steps-11a-to-11d-playing-and-saving)), 9f0 to 9f3b after 11d and before 9c, and 9f4 after 9e. Step 8 was dropped after 7h. emu64's static lists are the executable's own data, which the importer does not read, so compiling them at import would mean finding each list's program again in another process, by lists that are arrays in the game's code, 988 of them file-local, and the frame hash, which names retained meshes by their handles, would change with the order they are made. After 7h it would save little: over the port's measured run, two runs with each task timed, the 281 static lists compiled take 2.3 to 2.4 ms in all, 0.6 ms of it making their meshes and models on the device, and the longest task, the town's load, 2.5 to 4.1 ms, against 26 ms before 7h, of which 0.3 to 0.4 ms is compiling and 1.2 to 2.5 ms making its textures. The lists compile at first use, and the kit keeps each program by its list ([rendering.md](rendering.md), Retained models; [decisions.md](decisions.md) D43). Weighted skinning, which J3D's and HSD's envelopes need, is M7's. The other work above runs beside these steps, each item with its own tests.

**Exit:**

- Town gameplay runs on Windows, Linux and macOS (64-bit), simulates at the console's video rate and presents smoothly at 144 Hz and 360 Hz.
- Port goldens match Dolphin for at least 20 scenes, at 1x with every enhancement off.
- The emu64 differential test passes at every golden tick.
- The town replay stays within the performance budgets ([validation.md](validation.md)) at 360 Hz. Its CPU time per tick and per presented frame, and its draws and batches, are published beside the GX front end's drawing the original emu64 in the same build.
- Windows dragged and resized between 4:3, 16:9 and 21:9, and to sizes between, while the game runs lay out again from the next present: the 3D view keeps its vertical field of view, and the menus and HUD keep their anchored places, at the UI scale set and within the safe area. With widescreen off the game shows its original 4:3, pillarboxed. Each upscaler has a golden at its tier.
- Every capability that applies to the game is shown working or listed with its reason.
- The replay hash matrix agrees on every private CI host for 108,000 ticks (30 minutes at 60 Hz) of scripted play.
- Dolphin traces match for the same replays, or each divergence is explained.
- The floating-point helpers pass their differential tests.
- Interpolation shows zero unexplained snaps.
- A town saved in Dolphin loads in the port, and a town saved in the port loads in Dolphin, including as the visited town in the second slot.
- Seam complete: the port's build links no GX front end. Seam audit counts are published.

### Step specs

Each spec below is the whole of its step ([How a step is built](#how-a-step-is-built)). "As emu64 does" names the function of that name in the decompilation's `src/static/libforest/emu64/emu64.c` (`seg2k0` is in `emu64_utility.c` beside it), on ac-decomp-sonar's `port` branch, which the step follows as its source reads; a test's expected values are worked out by hand from that source, never taken from a run of the code under test. Paths are sonarlib's unless they say otherwise.

#### Step 2a: rigid skinning on the GPU sink

- **Does:** a draw whose mesh has joints draws each vertex by the transform its joint names, `xforms[joint]`, on the GPU.
- **Files:** `include/sonar/render.h` (comments only); `src/core/render/sink.hpp` (the mesh's highest joint), `renderer.cpp`, `null_sink.cpp`, `gpu_sink.cpp`; `shaders/mesh.hlsli`, ten new vertex shaders, `shaders/CMakeLists.txt`; `cmake/SonarShaders.cmake`; `tests/gpu/render_test.cpp`, `tests/unit/core/render_test.cpp`, `tests/unit/shaders/library_test.cpp`.
- **Declarations:** none new. The comments on `SL_VERTEX_JOINTS`, `SL_VERTEX_WEIGHTS`, `sl_mesh_desc`, `sl_draw_desc.xforms` and `sl_frame_mesh` say what Behavior says.
- **Behavior:**
  - **Meshes:** JOINTS is `SL_VERTEX_UINT8X4`, and only x is read. `sl_mesh_create` refuses JOINTS in another format or on a line or point mesh; `sl_frame_mesh` refuses JOINTS. WEIGHTS is accepted and ignored. The renderer keeps each mesh's highest joint; NULL vertices give 0.
  - **Check:** the null sink's submit check, which the GPU sink also runs, counts a draw whose `xform_count` is not above its mesh's highest joint as a problem, and the sink skips the draw.
  - **Storage buffers:**
    - `transforms`: three float4 rows a transform, the resolved frame's `xforms`. Written once a present, and only when the frame has a skinned draw, into a buffer that grows, through a cycling transfer buffer as `copy_previous_particles` writes.
    - `previous_transforms`: the same from `previous_xforms`, with motion vectors only.
    - `refs`: per frame slot, the `uint` handle ids of each skinned draw's `xforms`, written by the preparation worker.
    - Registers `t0`, `t1` and `t2` (`transforms`, `refs`, `previous_transforms`) in `space0`.
  - **Uniforms:** `b0` in `space1` holds per instance `SkinInstance { float4x4 clip_from_world; float4x4 previous_clip_from_world; uint4 joints; }`. `previous_clip_from_world` is there with motion vectors only, after `float4 pixels_per_clip`, which comes first. `joints.x` is where the draw's entries start in `refs`. The anchor is in `clip_from_world`. 51 instances fit a push, 28 with motion vectors.
  - **Shader:** `MESH_SKIN` in `mesh.hlsli`. `h = refs[joints.x + joint]`, `M = transforms[h - 1]`; the position goes to world space by `M`, and the normal, binormal and tangent by `M`'s 3x3. The rest runs as a rigid draw whose model is the identity: `clip_from_world`, `LightUniforms`' eye rows holding view from world, and generators reading the world-space attributes. There is no branch for handle 0, which recording refuses.
  - **Shaders:** `mesh_skin`, `mesh_color_skin`, `mesh_uv_skin`, `mesh_color_uv_skin` and `mesh_combiner_skin`, each with a `_motion` form. `sonar_add_shaders` gains `STORAGE_SOURCES`: shaders built without GLSL and ESSL, as the `gl` backend has no storage buffers.
  - **Pipelines:** `PipelineKey` gains `uint16_t joints_offset` (0xFFFF: none; vertex location 15) and is 60 bytes; `list_header` becomes `{9, 60}`. `ShaderId`, `shader_names`, `mesh_vertex_shader`, `mirror_layout` and `create_pipeline` take the skinned forms.
  - **Batching:** order-independent skinned draws batch as instances, as rigid ones do.
- **Leaves out:** weights (M7), the `gl` backend (not built), point meshes, frame meshes, merging, and per-draw values in storage buffers.
- **Proof:**
  - `gpu_render`:
    - two quads, one by joint 0 and one by joint 1, read back equal to the same quads drawn rigidly by each transform (edges between pixel centers), in color and motion vectors, at alpha 0, 0.5 and 1 between two ticks;
    - 120 skinned order-independent draws, more than a push, equal the same draws in order;
    - a lit combiner draw on a turned joint equals the rigid draw, within 2;
    - a generator reading the position, with matrix M on a skinned draw, equals the rigid draw by the joint with M times the joint;
    - a stretched view's anchor moves a skinned draw as it moves the rigid one.
  - `core_render`: the joint check (one problem, the draw skipped) and each refusal.
  - `shaders_library`: the ten shaders, with two storage buffers each (three with motion vectors) and no GLSL or ESSL.
- **Docs:** rendering.md (Retained models, Skinning); validation.md (the `gpu_render` paragraph).

#### Step 2b: models and instances in core

- **Does:** a model is made once from sections, each a draw's mesh, range, material, values and joints; an instance records every section's draw in one call, with this tick's joints and its overrides.
- **Files:** `include/sonar/render.h`; `src/core/render/render.hpp`, `frame.hpp`, `renderer.cpp`, `render_api.cpp`, `resolve.cpp`, `null_sink.cpp`; `tests/unit/core/render_test.cpp`, `render_c.c`.
- **Declarations:**

  ```c
  typedef struct sl_model { uint32_t id; } sl_model;
  typedef struct sl_model_section {
      uint32_t mesh; /* index into the model's meshes */
      sl_range range;
      sl_material material; /* 0: every instance gives one */
      const sl_texture_binding* textures;
      uint32_t texture_count;
      const uint32_t* joints; /* draw transform n is the instance's joints[joints[n]]; NULL: the instance's joints */
      uint32_t joint_count;
      sl_vec4 color;
      const sl_combiner_params* combiner_params;
      sl_draw_class cls;
      uint32_t flags; /* SL_DRAW_* */
  } sl_model_section;
  typedef struct sl_model_desc {
      const sl_mesh* meshes;
      uint32_t mesh_count;
      const sl_model_section* sections;
      uint32_t section_count;
      uint32_t joint_count;
      const char* debug_name;
  } sl_model_desc;
  SL_API sl_model sl_model_create(const sl_model_desc* desc);
  SL_API void sl_model_release(sl_model model);

  #define SL_SECTION_SKIP 0x1u /* sl_instance_section.flags: the section draws nothing */
  typedef struct sl_instance_section {
      uint32_t flags;
      sl_material material;                      /* 0: the section's */
      const sl_vec4* color;                      /* NULL: the section's */
      const sl_combiner_params* combiner_params; /* NULL: the section's */
      const sl_texture_binding* textures;        /* with texture_count 0: the section's */
      uint32_t texture_count;
      const sl_xform* texture_xforms;
      uint32_t texture_xform_count;
      const sl_light* lights;
      uint32_t light_count;
      sl_mesh mesh; /* a frame mesh in place of the section's mesh and range; 0: the section's */
      sl_range range;
  } sl_instance_section;
  typedef struct sl_instance_desc {
      sl_model model;
      const sl_xform* joints;
      uint32_t joint_count;                /* the model's */
      const sl_instance_section* sections; /* NULL, or one per section */
      sl_anchor anchor;
      uint64_t id;
  } sl_instance_desc;
  SL_API sl_result sl_frame_instance(sl_frame* frame, sl_view view, const sl_instance_desc* desc);
  ```

  Appended: `uint32_t max_models` to `sl_render_desc` (live and pending release; 0: 4096), and `uint32_t models` to `sl_render_stats` (alive, counting those pending release).
- **Behavior:**
  - **Models:** a model holds its meshes' and materials' handles, not the resources; the sink checks them at submit, as a draw's. Release is deferred as a mesh's.
  - **`sl_model_create` refuses**, with the zero handle: a NULL desc; `mesh_count` 0 or NULL `meshes`; `section_count` 0 or NULL `sections`; a section's mesh index past `mesh_count`; `joint_count` 0; a section's joint index not below `joint_count`; a section `joint_count` with NULL `joints`; `texture_count` above `SL_DRAW_MAX_TEXTURES`, or NULL `textures` with a count; `max_models` reached; the module stopped.
  - **Recording:** `sl_frame_instance` records one draw per section not skipped, in section order, each as `sl_frame_draw` would record:
    - mesh and range: the instance section's frame mesh and range when its mesh is not 0, else the section's;
    - material: the instance section's when not 0, else the section's;
    - transforms: the instance's `joints[section.joints[n]]` for each n, or the instance's joints when `section.joints` is NULL;
    - color and combiner values: the instance section's when not NULL, else the section's;
    - textures: the instance section's when its `texture_count` is above 0, else the section's;
    - texture transforms and lights: the instance section's;
    - class and flags: the section's; anchor: the instance's.
  - **Limits:** the draws count against `max_draws`, and their transforms, texture transforms, textures and lights against the reference limits. When any is full, `SL_ERROR_BUSY`, counted as one overflow, and nothing of the instance is recorded.
  - **Refusals:** `SL_ERROR_INVALID_ARGUMENT` for a NULL frame or desc, a view not of this frame, a zero, stale or released model, `joint_count` other than the model's, a zero joint or one not of this frame, and override counts or handles `sl_frame_draw` would refuse.
  - **Identity:** an `id` of 0 inside an owner gives `SL_ID(owner, n)`, n counting that owner's instances from 0 apart from its transforms and frame meshes; 0 outside any owner gives none, and the draws match as plain draws do. An instance's draws match the previous frame's by (instance id, model, section index), whatever order the instances were recorded in. An id given to more than one instance in a frame matches nothing in it or in the next frame, as a repeated transform id does. The draws of an instance with an id are left out of matching through transforms, so a plain draw's place among its first transform's draws counts plain draws and draws of instances without an id. Values blend only when mesh, range and material agree, and snap when the draw's first transform snaps, as for plain draws. `sl_xform_forget(owner)` stops the owner's instances matching, as it stops its transforms.
  - **Hash:** the frame hash gains a trailing section only when the frame has a draw recorded by `sl_frame_instance`: for each draw in recorded order, its instance's id (u64; 0 for a plain draw or an instance without one), its model (u32; 0 for a plain draw) and its section index (u32; 0 for a plain draw). The seed is unchanged, so frames without instance draws hash as before.
- **Leaves out:** any GPU sink change (instance draws reach it as plain draws), merging, models from imported data, weights.
- **Proof** (`core_render`):
  - an instance resolves to the draws, transforms, values and order its sections give recorded one by one with `sl_frame_draw`;
  - each override replaces its own field and nothing else; `SL_SECTION_SKIP` drops its section; a joint map picks the instance's joints;
  - two instances of one model recorded in the opposite order the next tick blend with their own previous draws;
  - id 0 under an owner gives `SL_ID(owner, n)` with its own count; outside any owner, the draws match as plain draws;
  - every refusal of create and of recording; `SL_ERROR_BUSY` at each limit with nothing recorded and one overflow;
  - `models` counts a released model until it is destroyed; `max_models`;
  - a frame without instances hashes as before; one with them hashes to a fixed value;
  - `render_c.c` compiles the declarations as C.
- **Docs:** rendering.md (Retained models, Models); time-and-interpolation.md (Identity).

#### Step 2c: a material's depth offset

- **Does:** a material moves its fragments' depth by a constant, as GX's decal offset in emu64's projections does.
- **Files:** `include/sonar/render.h`; `src/core/render/sink.hpp` (the material's offset), `renderer.cpp`, `material_cache.cpp`, `gpu_sink.cpp`; `tests/gpu/render_test.cpp`, `tests/unit/core/material_cache_test.cpp`, `tests/unit/core/render_test.cpp`.
- **Declarations:** appended to `sl_material_desc`: `float depth_offset; /* added to clip z times w: depth moves by it; 0: none */`.
- **Behavior:** clip z += `depth_offset` × w. `sl_material_create` and `sl_material_cache_get` refuse a value that is not finite; the offset is part of the cache's key, with or without `SL_MATERIAL_NO_DEPTH_TEST`, as the depth written moves too. The GPU sink folds it into every clip matrix the draw uses (row 2 += offset × row 3): rigid, skinned, frame mesh and particle draws, and the previous clip for motion vectors.
- **Leaves out:** slope-scaled offsets; the null sink draws nothing, so only the refusal reaches it.
- **Proof:**
  - `gpu_render`: a draw at the depth of one before it, under `SL_DEPTH_LESS`, passes with −0.0001 and fails with 0 and +0.0001, for rigid, skinned and frame mesh draws;
  - `core_material_cache`: two offsets give two materials; NaN and infinity are refused and not kept;
  - `core_render`: `sl_material_create` refuses NaN and infinity.
- **Docs:** rendering.md (Materials, a line on the offset).

#### Step 2d: normal matrices

- **Does:** a transform can carry its own normal matrix, GX's, for lighting and for skinned attributes.
- **Files:** `include/sonar/render.h`; `src/core/render/render.hpp`, `frame.hpp`, `renderer.cpp`, `render_api.cpp`, `resolve.cpp`, `null_sink.cpp`, `gpu_sink.cpp`; `shaders/mesh.hlsli`; `tests/gpu/render_test.cpp`, `tests/unit/core/render_test.cpp`, `render_c.c`.
- **Declarations:**
  - `SL_API sl_result sl_xform_set_normal(sl_frame* frame, sl_xform xform, const sl_mat34* normal);`
  - Appended to `sl_resolved_frame`: `const sl_mat34* normal_xforms; /* indexed as xforms: the normal matrix set, or the transform's own matrix; NULL when the frame sets none */`.
- **Behavior:**
  - **Setting:** GX's normal matrix for a transform of this frame; its translation is ignored. Once per transform per frame. `SL_ERROR_INVALID_ARGUMENT` for a NULL frame or normal, a frame not being recorded, a transform not of this frame, an element that is not finite, or a second call for the same transform; `SL_ERROR_NOT_INITIALIZED` when the module is stopped. Each refusal counts as a problem but a NULL normal, as `sl_frame_draw`'s count all but a NULL desc.
  - **Use:** a rigid draw's lighting and emboss take the eye normal, binormal and tangent through the view's rotation times its first transform's N, as GX takes all three through the normal matrix; its generators still read model-space attributes. A frame mesh draw is a rigid draw here. A skinned draw takes its normal, binormal and tangent to world space through its joint's N in place of the joint's 3x3, and to view space through the view's rotation.
  - **Blending:** element by element when the transform blends and both frames set one; else the current frame's.
  - **Hash:** a trailing section after the instances', written only when the frame sets a normal matrix: for each transform in recorded order, u32 1 and N's twelve floats row by row when it has one set, else u32 0. The seed is unchanged.
  - **GPU sink:** `LightUniforms` takes six rows an instance, the position's then the normal's (a skinned instance's normal rows are the view's rotation from world), so a lit or embossed batch holds at most 32; `transforms` takes six rows a transform; `previous_transforms` keeps three. `mesh.hlsli` takes the eye normal from the normal rows.
- **Leaves out:** normal matrices for particles, whose quads face the view; a normal matrix's own identity (it blends with its transform).
- **Proof:**
  - `gpu_render`: a lit draw whose N differs from its 3x3 equals the CPU's lighting through N, within 2, rigid and skinned; a lit batch of 40 instances; blending at 0.5 equals the CPU's at the blended N; an emboss generator reads N; with none set, every earlier readback is unchanged.
  - `core_render`: each refusal; the resolved matrices, set, unset and blended; a frame without normal matrices hashes as before.
  - `render_c.c` compiles the declaration as C.
- **Docs:** rendering.md (Retained models, Normal matrices); time-and-interpolation.md (a line on normal matrices).

#### Step 3: emu64's draw state

- **Does:** the kit keeps emu64's tiles from its tile commands, converts N64 texels, and gives each draw its texture matrices, generators and decal offset, as emu64's handlers and dirty_check do.
- **Files:** in `kits/emu64`: `include/sonar/emu64/texture.h`, `material.h`; `src/texture.cpp`, new `src/texture.hpp`, new `src/tiles.cpp`, new `src/texconv.cpp`, `src/material.cpp`, `src/material.hpp`; `CMakeLists.txt`; new `tests/tiles_test.cpp`, `tests/material_test.cpp`, `tests/material_c.c`, `tests/texture_c.c`. Outside it, `tests/package/main.c`, which creates the textures before the materials.
- **Declarations:**
  - `texture.h`:
    - `SL_API int sl_emu64_tile_command(sl_emu64_textures* textures, uint32_t w0, uintptr_t w1, const void* image);` takes G_SETTIMG, G_SETTILE, G_SETTILE_DOLPHIN, G_SETTILESIZE, G_LOADBLOCK, G_LOADTILE and G_LOADTLUT, and returns 1, or 0, changing nothing, for any other command byte or a NULL `textures`. `image` is the address seg2k0 resolves the command's address to: G_SETTIMG's image, and a Dolphin G_LOADTLUT's palette; the other commands ignore it.
    - `SL_API void sl_emu64_textures_reset(sl_emu64_textures* textures);` is emu64_init's part: every tile black, as create leaves it; the tile state zeroed (each tile's G_SETTILE, G_SETTILE_DOLPHIN and G_SETTILESIZE, its size, the image, the TMEM map, the dirty flags and the palette addresses G_LOADTLUT compares); the palettes' entries and the converted texels kept. NULL is ignored.
    - `sl_emu64_set_tile` stays: it sets a tile until the tile's next setup, and touches no command state.
  - `material.h`:
    - `SL_API sl_emu64_materials* sl_emu64_materials_create(sl_emu64_textures* textures);` whose tiles it reads and sets up; NULL for a NULL `textures`. The textures outlive the materials. `sl_emu64_materials_reset` is the rest of emu64_init: the port calls both.
    - `SL_API void sl_emu64_set_texture(sl_emu64_materials* materials, uint32_t w0, uint32_t w1);` G_TEXTURE's words: on, tile and level in w0, the scales in w1.
    - `SL_API void sl_emu64_set_texture_adjust(sl_emu64_materials* materials, uint32_t mode);` G_SPECIAL_1's G_SPECIAL_TA_MODE parameter: G_TA_N64 (0) or G_TA_DOLPHIN (1).
    - `SL_API void sl_emu64_set_look_at(sl_emu64_materials* materials, uint32_t axis, const int8_t dir[3]);` G_MOVEMEM's look-at direction: axis 0 for G_MVO_LOOKATX, 1 for G_MVO_LOOKATY. Another axis, or a NULL `dir`, is ignored.
    - in `sl_emu64_draw_material`, `reserved` becomes `uint8_t texture_matrices` (bit n: coordinate generator n reads through `texture_mtx[n]`), and `sl_mat34 texture_mtx[2]` is appended.
  - `src/texture.hpp` (internal):
    - the texture block of dirty_check: `(textures, tile, n_tiles, othermode_high)`, which sets up each dirty tile of the range and returns whether tile 0 or 1 was dirty on entry;
    - marking every tile dirty, for the geometry mode;
    - each tile's state as texture_matrix, texture_gen and draw_rectangle read it: its G_SETTILESIZE's `sl` and `tl` as emu64 keeps them (settilesize_dolphin_cmds), its width and height (texture_info), and its `shifts` and `shiftt` (a Dolphin tile's own).
  - `src/material.hpp` (internal) gains an accessor for the materials' texture state: G_TEXTURE's on, tile, level and scales (texture_scale_s and texture_scale_t), the adjust mode, the look-at, othermode high, and the textures object.
- **Behavior:**
  - **Tiles:** each command as its emu64 handler (dl_G_SETTIMG, dl_G_SETTILE, dl_G_SETTILE_DOLPHIN, dl_G_SETTILESIZE, dl_G_LOADBLOCK, dl_G_LOADTILE, dl_G_LOADTLUT), with emu64's debug flags (aflags) clear:
    - Only G_SETTILE, G_SETTILE_DOLPHIN and G_SETTILESIZE mark a tile dirty. A geometry mode that changes G_TEXTURE_GEN marks all eight dirty (dl_G_GEOMETRYMODE).
    - G_LOADBLOCK writes no TMEM map entry past the map's 128, where emu64 writes past its array.
    - G_LOADTLUT loads palette `tlut_name` and each one after it, 16 entries on, while entries remain and the palette is below 16; emu64 goes on past 15, and never ends for a count that is not a multiple of 16.
    - A Dolphin G_LOADTLUT loads its first 256 entries at most, as `sl_emu64_load_palette` keeps them. A NULL palette is an address like any other: it is compared and kept, and loads nothing.
    - Memory is read where `image` points, as given. emu64 rounds a Dolphin tile's image and a Dolphin palette down to 32 bytes when it is not aligned; the kit does not, as the host's layout need not keep the console's alignment.
    - Texels are read in the console's byte order, and palettes in the host's (texture.h, decisions.md D16).
  - **Setup:** a dirty tile is set up as dirty_check sets it up: a Dolphin tile from its G_SETTILE_DOLPHIN, else as setup_texture_tile does.
    - A setup that emu64 returns from early leaves the tile as it was: line 0, a TMEM entry with no address, or no converted texels.
    - A block load of G_IM_SIZ_32b leaves the tile as it was: emu64 shifts its height left by 2 − 3, and what that gives on the console is not known.
    - A size formats/gx refuses (`sl_gx_texture_size` 0: a side past 1024, or 0) converts nothing and leaves the tile as it was; texture_info is still written, as emu64 writes it, so texture_matrix reads its width and height.
    - A Dolphin tile whose image is NULL is a tile without texels, which a draw binds as white.
    - The format is fmtxtbl's, I4 where it has none. A format formats/gx has no texels for leaves the tile as it was, as a refused `sl_emu64_set_tile` does.
    - Wrap is as setup_texture_tile picks it, and a Dolphin tile's is its own.
    - A tile is point sampled when othermode high has no G_TF_BILERP or has G_CYC_COPY at its setup, and linear otherwise.
  - **N64 texels:**
    - Converted as texconv_tile does, through texconv_block_new and texconv_tile_new as setup_texture_tile calls them, the odd-line swap (tmem_swap) included. A line size of 0, which the tile path and a block load with `th` above 0 pass, swaps no line: emu64 divides by 0 there, which gives 0 on the console.
    - Sizes are as get_dol_wd_ht gives them, with the blocks {8, 8}, {8, 4}, {4, 4} and {4, 4}.
    - texconv_tile writes its blocks one after another, so the kit's texels are its output as it is: G_IM_SIZ_32b writes nothing, and a last block row or column its loop skips (a side one past a multiple of its block, or of 1) writes nothing, the block rows after a skipped column landing a block earlier than GX reads them. What it leaves unwritten reads 0.
    - Palettes are converted as dl_G_LOADTLUT asks tlutconv_new to: always from RGBA5551 to RGB5A3, whatever othermode high's TLUT type, so IA16 never arises. A Dolphin palette, or one from a Dolphin image, is copied as it is. A load from the palette's last address since the reset changes nothing, as emu64 compares it.
    - Converted texels are kept by content. A setup converts into a buffer found by its format, width, height and bytes, which are compared in full: setups that convert to the same texels share one buffer. A buffer that no tile has held at `sl_emu64_textures_frame` for 30 frames is released.
    - emu64's caches key by source address alone, so emu64 can show an earlier conversion after the bytes, or the tile's size or format, at that address change. The kit shows the texels as they are at the setup.
  - **Draws:** `sl_emu64_material` runs dirty_check's texture block before the rest of the material.
    - The block runs with (G_TEXTURE's tile, its level, 1) for triangles, (the tile, 0, 0) for a texture rectangle, and not at all for a fill rectangle (emu64's −1). It covers the tiles from `tile` to `tile + n_tiles + 1`, inclusive, each `& 7`.
    - It marks the texture matrices dirty when tile 0 or 1 is dirty on entry, whether or not the range covers them. Only a triangle draw then runs texture_matrix.
    - texture_matrix runs only while G_TEXTURE is on. It does nothing for a tile whose width or height is 0, as after a reset. The bilerp adjustment is 0 under G_TA_DOLPHIN, without G_TF_BILERP or under G_CYC_COPY, and 8 otherwise. Its matrix is C_MTXLightOrtho's, with the scales 0.5 and −0.5 and the translations 0.5 and 0.5.
    - texture_gen follows texture_matrix for tiles 0 and 1 under G_TEXTURE_GEN. Its model-view matrix is dead code and is left out.
    - G_TEXTURE's scale and the look-at reach a matrix only when it is next made, after tile 0 or 1 is next dirty, as emu64 delays them.
  - **Generators:** coordinate generators 0 and 1 each keep a state until it changes, as GX keeps them; `sl_emu64_materials_reset` sets both to identity.
    - **Identity:** TEX0 through no matrix, as a 2x4 generator. This is set by the reset, by a texture rectangle for generator 0, and for generator 1 outside G_CYC_COPY.
    - **Matrix:** TEX0 through its texture matrix, as a 2x4 generator, after texture_matrix sets that generator.
    - **Normal:** the normal through its texture matrix, as a 3x4 generator, after texture_gen sets it.
    - The draw's material describes each generator its stages read as GXSetTexCoordGen2 sets one: TEX0 as `SL_TEXGEN_MATRIX` from `SL_TEXGEN_FROM_TEXCOORD0`, not projected, `abc1` 0; the normal as `SL_TEXGEN_MATRIX` from `SL_TEXGEN_FROM_NORMAL`, projected, `abc1` 1.
    - `texture_matrices` has bit n set for a generator the draw's stages read (below the material's generator count) in the matrix or normal state, and `texture_mtx[n]` is the matrix emu64 loaded for it: a 2x4's rows 0 and 1, with row 2 (0, 0, 1, 0). A generator in the identity state has its bit clear and `texture_mtx[n]` the identity.
    - Generators past 1, and a fill rectangle's count of 0, stay as material.h gives them.
  - **Decals:** a triangle draw's depth offset is −0.0001 under G_DECAL_LEQUAL and +0.0001 under G_DECAL_GEQUAL, when othermode low has ZMODE_DEC and the geometry mode has G_ZBUFFER and not G_DECAL_EQUAL's bit; it is 0 otherwise, and for rectangles. It is the same under either projection type: set_position moves the vertex in view space so that its z / w under the projection changes by exactly that, which step 2c's constant offset gives. The kit's `same_desc` (`src/material.cpp`) compares `depth_offset`.
- **Leaves out:** display lists, transforms and recording (steps 4 and 5); the port's glue. Multiplying a normal generator's matrix by the camera's rotation, once joints are world matrices, is step 5's.
- **Proof** (`kit_emu64`), each case worked by hand from emu64's handler:
  - each tile command's state, and a block and a tile load of each N64 size with the odd-line swap and without (line 0);
  - G_LOADTLUT over several palettes, stopping at 15; each palette conversion; the same address loading nothing;
  - wrap and point sampling from each of setup_texture_tile's cases; a Dolphin tile; each early return leaving the tile as it was;
  - a skipped last block reading 0;
  - two setups of equal texels sharing a buffer, and a buffer released after 30 frames unheld;
  - the texture matrix for both adjust modes, for BILERP and not, and the delayed scale and look-at;
  - texture_gen's matrices with a look-at;
  - a texture rectangle leaving generator 0 at identity for the triangles after it;
  - G_TEXTURE_GEN changing in the geometry mode dirtying every tile;
  - the decal offset under each decal mode, without G_ZBUFFER, without ZMODE_DEC and for both rectangles;
  - `sl_emu64_textures_reset` blackens the tiles and keeps the palettes;
  - the C files compile the declarations as C.
- **Docs:** rendering.md (Retained models, the emu64 paragraph); texture.h's and material.h's header comments.

#### Step 4a: emu64's compiler

- **Does:** a display list becomes a program: the operations emu64's handlers run for its commands, in order, with its static geometry compiled into core models whose vertices keep their model-space values and name the matrix each is drawn under.
- **Files:** in `kits/emu64`: new `include/sonar/emu64/gfx.h`; new `src/compile.hpp`, `src/compile.cpp`; `CMakeLists.txt`; new `tests/compile_test.cpp`, `tests/gfx_c.c`.
- **Declarations:**
  - `gfx.h`: `typedef struct sl_emu64_gfx { uint32_t w0; uintptr_t w1; } sl_emu64_gfx;`, a command as the port's widened `Gfx` holds it.
  - `src/compile.hpp` (internal):
    - the static ranges: adding a range [begin, end); a span is static when it lies inside one range;
    - compiling a list, at its first command, under a G_TEXTURE_GEN bit at entry, into a program;
    - the program cache, keyed by (list, G_TEXTURE_GEN at entry): finding or compiling a program, marking a range written, and hashing every program's ranges again at its next use;
    - the program: its operations, captures, models, ranges and hash, and its counts, as Behavior says. Each model keeps its vertices and indices as well as its core mesh and model, for the tests and for step 8.
- **Behavior:**
  - **Reading:** the compiler reads the list's commands from its first, as emu64's dispatch loop does after a G_DL, until G_ENDDL, a call, a jump or an abort. It never follows a G_DL. Each command advances as its handler moves `gfx_p`: G_TEXRECT takes 3 commands, G_MOVEWORD's G_MW_CLIP 4 and G_MW_LIGHTCOL 2, G_MOVEMEM's G_MV_MATRIX 2, G_TRIN, G_TRIN_INDEPEND and G_QUADN their faces' commands, and G_TRI2 the run of G_TRI1 and G_TRI2 commands it draws as one. emu64's debug flags (aflags) are clear and its polygons on. A static list whose commands run past the range holding its first command ends with a jump to the first command outside it, as does a list that passes 1<<20 commands; both are counted. An operation that starts inside the range is read whole, G_TRI2's run included, its commands outside the range read and hashed with the program, and the jump goes to the command after it.
  - **Operations:** each command becomes one operation, which step 4b runs:
    - **state**, the command's words as they are, its address resolved and the memory it names read only at replay: G_SETCOMBINE, G_SETCOMBINE_NOTEV, G_SETCOMBINE_TEV, G_SETOTHERMODE_H, G_SETOTHERMODE_L, G_RDPSETOTHERMODE, G_GEOMETRYMODE, G_SETPRIMCOLOR, G_SETENVCOLOR, G_SETBLENDCOLOR, G_SETFOGCOLOR, G_SETFILLCOLOR, G_SETTEXEDGEALPHA, G_SETPRIMDEPTH, G_SETSCISSOR, G_TEXTURE, G_SPECIAL_1, G_MOVEWORD, G_MOVEMEM, G_RDPHALF_1, and step 3's tile commands;
    - **matrix**: G_MTX, its parameters and address. The matrix is read at replay, wherever it lies;
    - **pop**: G_POPMTX;
    - **load**: a G_VTX whose address seg2k0 takes as a host pointer and whose vertices, 16 bytes each, are static, in a program that is not transient; its vertices are compiled;
    - **vertex hole**: any other G_VTX, read at replay;
    - **draw**: G_TRI1, G_TRI2 with its run, G_TRIN, G_TRIN_INDEPEND, G_QUADN and G_QUAD (Draws);
    - **cull**: G_CULLDL's first and last vertex;
    - **rect**: G_TEXRECT with its two following commands, and G_FILLRECT;
    - **call**: G_DL with G_DL_PUSH, which ends the program. The called list can load and move emu64's vertex entries, change G_TEXTURE_GEN and load matrices, so the command after the call starts a program of its own, found by (its address, G_TEXTURE_GEN when the call returns), in which every entry is the caller's again. **Jump**: G_DL with G_DL_NOPUSH, and G_BRANCH_Z, which emu64 always takes, to the address in `rdpHalf_1`. Both keep the command's address, resolved at replay. **GX list**: G_DL with any other parameter, which emu64 hands to `GXCallDisplayList` with its length;
    - **end**: G_ENDDL;
    - **abort**: a command byte outside emu64's table, at which emu64 stops the task;
    - **nothing**, as emu64 only counts or logs them: G_LINE3D, G_MODIFYVTX, G_LOAD_UCODE (whose microcode type nothing reads), G_SETCIMG, G_SETZIMG, G_RDPFULLSYNC, G_RDPLOADSYNC, G_RDPPIPESYNC, G_RDPTILESYNC, G_SPNOOP, and each byte the table gives dl_G_NOOP (G_NOOP's 0x00 among them), or no handler.
  - **Static:** a list is static by emu64's texture-cache rule: its first command lies in a static range. The port adds the executable's read-only and initialized data and each range `emu64_texture_cache_data_entry_set` registers (step 6g). A list that is not static compiles each time it runs, into a transient program: every G_VTX in it is a vertex hole, and it has no models. A static program records the ranges it read, its commands and its loads' vertices, and their hash (`sl_hash64`). A range marked written drops each program that read it, which compiles again at its next use; hashing again compiles again a program whose hash changed, and counts it.
  - **Vertices:** the compiler follows emu64's 128 vertex entries through the program:
    - an entry is the caller's until the program loads it, a load's, or a vertex hole's; a program starts with every entry the caller's, at a list's first command or at a call's return;
    - a load fills entries from v0 = (vn >> 1) − n, as dl_G_VTX computes it; entries at or past 128 are not loaded, and counted, where emu64 writes past its array;
    - a loaded vertex keeps its position (s16 to float), its normal (s8 to float, normalized under G_TEXTURE_GEN), its four color bytes as they lie, its coordinates (s16 to float) and its flag, forced shared under G_TEXTURE_GEN;
    - G_TEXTURE_GEN at each point is known from its value at entry and the program's G_GEOMETRYMODE commands, merged as dl_G_GEOMETRYMODE merges them.
  - **Captures:** a capture is a pair of matrices replay takes from emu64's state. A **current** capture is `position_mtx_stack[top]` and `model_view_mtx`; a **nonshared** capture is the position and normal matrices the last G_MTX loaded into GX's NONSHARED, which G_POPMTX leaves in place. A program has a current capture for each span its matrix and pop operations bound, and a nonshared capture for each span its matrix operations bound, as G_POPMTX leaves GX's NONSHARED matrices in place; each is taken where the span's first operation that uses it runs.
  - **Draws:** a draw's group is shared or nonshared by its first vertex's flag, as setup_1tri_2tri_1quad picks it: the first triangle's for G_TRI2's run, and for G_TRIN, G_TRIN_INDEPEND and G_QUADN the vertex their header's 5-bit `f0v0` names, which emu64 passes even for 7-bit faces. A draw is compiled when that vertex and every vertex it names are a load's vertices that no draw has moved, and its group is one of:
    - shared: each shared vertex drawn by the current capture of its load's span, as dl_G_VTX transformed it; each nonshared vertex by the current capture of the draw's span, as set_position transforms it in place, which moves it, so a nonshared vertex used twice in the draw makes it a CPU draw;
    - nonshared, outside G_TEXTURE_GEN: every vertex nonshared, each drawn by the draw's nonshared capture.
    - Any other draw is a **CPU draw**, counted, which step 4b works out as set_position does. Under G_TEXTURE_GEN a nonshared group's normals are transformed in place, which moves its vertices. A CPU draw moves the vertices set_position moves; when its group vertex is not a load's, its group is known only at replay, so every nonshared load vertex it names counts as moved.
  - **Sections:** a model's first draw starts a section, and so does a compiled draw that runs dirty_check (all but G_QUAD) when a state operation has run since the model's last draw that ran it, or the model has no such draw; any other compiled draw joins the section before it. A G_QUAD draws with the material of the last dirty_check, as emu64 runs none for it.
  - **Models:** one per run of compiled draws. A model ends before a CPU draw, cull, rect, call, jump, GX list, end and abort, before a projection matrix, G_MOVEMEM's G_MV_VIEWPORT and G_SETSCISSOR, which change the view, and before a draw that would give it a 257th joint.
    - **Joints:** the captures its vertices are drawn by, in order of first use.
    - **Mesh:** one triangle mesh: POSITION FLOAT3, NORMAL FLOAT3, COLOR UNORM8X4, TEXCOORD FLOAT2, JOINTS UINT8X4 (x the joint, the rest 0), with 16-bit indices while its vertices fit them. One vertex per (load, entry, capture), so a vertex drawn by two captures is two. Triangles in drawing order; a quad as (v0, v1, v2) and (v0, v2, v3), as GX's quads draw.
    - **Sections:** each an index range with material 0, no textures, no joint map, color (1, 1, 1, 1), no combiner values, `SL_DRAW_CLASS_UNKNOWN` and no flags; replay gives each section's material.
  - **Normal generators:** a section's normals reach its generators through its joints' normal matrices (step 2d), as emu64's reach them in view space, so a generator's `texture_mtx` is used as it is. Splitting the camera from the world, and the generator's matrix with it, is step 5's.
- **Leaves out:** running a program (4b); recording (step 5); keeping models by content and their order-independent flag (step 7); compiling at import (step 8).
- **Proof** (`kit_emu64`, on hand-built lists, the expected values worked by hand from emu64's handlers):
  - each command byte of the dispatch table, and one outside it, lands in its operation, advancing as its handler does, G_TRI2's runs included;
  - a model's mesh holds each vertex's values and joint, and its sections' ranges break at a state operation and not at a G_QUAD;
  - loads by shared and nonshared vertices, under G_TEXTURE_GEN and not; a vertex drawn by two nonshared captures across G_MTX is two vertices; G_POPMTX keeps the nonshared capture and changes the current one;
  - each CPU draw case counted: a moved vertex, a caller's entry, a vertex hole's, a shared vertex in a nonshared group, a nonshared vertex twice in a draw, a group vertex not a load's and the moves that follow from it;
  - G_TRIN's and G_QUADN's group taken from the header's 5-bit `f0v0` with 7-bit faces;
  - a call ends its program, and the program at its return starts with every entry the caller's, keyed by G_TEXTURE_GEN;
  - each model boundary, and the 257th joint;
  - a transient program has no models; a load past entry 127 counted;
  - a list past its range, and one past 1<<20 commands, ends with its jump; an operation and a G_TRI2 run crossing the range's end are read whole and hashed;
  - the cache: one program per (list, G_TEXTURE_GEN); a written range compiles again; a changed hash compiles again and counts;
  - `gfx_c.c` compiles `gfx.h` as C.
- **Docs:** rendering.md (Retained models, the emu64 paragraph).

#### Step 4b: emu64's replay

- **Does:** a task's display list runs through programs: the replay keeps the state emu64's handlers keep beside the materials and textures objects, and gives a visitor each model's instance with its joints' matrices and its sections' materials, each draw worked out on the CPU, each rectangle, each GX list and each view change.
- **Files:** in `kits/emu64`: new `src/replay.hpp`, `src/replay.cpp`; `CMakeLists.txt`; new `tests/replay_test.cpp`.
- **Declarations** (`src/replay.hpp`, internal):
  - the replay, made on a materials object, its textures and a program cache; resetting it, as emu64_init's part for its state; running a task from a list, as emu64_taskstart_r;
  - the visitor: an instance (program, model, each joint's position and normal matrix, each section's `sl_emu64_draw_material`); a CPU draw (its triangles' vertices with positions and normals after GX's matrix, colors and coordinates, and its draw material); a rectangle (its commands and draw material); a GX list (address and length); a view change. Each event reads the replay's state through an accessor: the projection as `sl_emu64_projection`, `position_mtx`, the viewport as GXSetViewport's arguments, the scissor, and emu64's lights.
- **Behavior:**
  - **State:** as emu64's handlers keep it: the model-view and position stacks (10), `position_mtx`, `model_view_mtx`, the projection, the NONSHARED position and normal matrices, the 128 vertex entries, the 16 segments, `rdpHalf_1`, the geometry mode, the lights and their count, the viewport, the scissor and the list stack (18). Reset leaves them as emu64_init does; the NONSHARED matrices are the identity when the replay is made and keep their values across resets, as GX keeps them.
  - **Operations,** each as its emu64 handler:
    - **state** sets the materials and textures objects through their setters, as the handler sets emu64's state, and the replay's own part of it. An address resolves through seg2k0 (segments, `0x03000000` up to `0x10000000`; below that, counted and used as it is); the memory it names is read then.
    - **matrix** and **pop** as dl_G_MTX and dl_G_POPMTX. A projection G_MTX gives `sl_emu64_set_projection`; its row 3, which N64Mtx_to_DOLMtx leaves unset, is 0, and its perspective test reads element (3, 3)'s integer part, the u16 the console's `(*mtx)[1][3]` gives. A pop below 0 stops at 0, and counts, where emu64 reads before its stack.
    - **load** fills the entries from the program, and a **vertex hole** reads the vertices as dl_G_VTX does. The replay keeps each entry's source and the matrices applied to it since, and works out its values only when a CPU draw, a cull or another program reads them.
    - **draw:** the first draw of a section that runs dirty_check gives the section's material, `sl_emu64_material` for triangles; any other uses the last material given, as emu64 keeps GX's state. At a model's end the visitor gets its instance: each joint's capture, taken where 4a says, and each section's material.
    - **CPU draw:** the vertices as set_position gives them, moving the entries it moves, with its material as a section's.
    - **cull** as dl_G_CULLDL, its flags kept on the entries; a culled list returns as G_ENDDL does.
    - **rect:** `sl_emu64_material` for the rectangle, then the visitor.
    - **call** pushes the address of the command after it and runs the program of the list it resolves to; past 18 levels it counts and jumps without the push, as emu64 does. **Jump** runs the program in place of the current one. **End** pops an address and runs the program there, or ends the task at the bottom. Each program is found by its address and the geometry mode's G_TEXTURE_GEN when it starts. **Abort** ends the task, counted.
    - **GX list:** the visitor, counted.
  - **Views:** the visitor gets a view change after each projection G_MTX, G_MV_VIEWPORT and G_SETSCISSOR.
  - **Bound:** a task that runs 1<<22 operations ends, counted, where emu64 would loop; a model it leaves open gives no instance.
- **Leaves out:** recording the events into a frame, and identity (step 5); the port's entry points (steps 6a and 6g).
- **Proof** (`kit_emu64`, on hand-built lists, the expected values worked by hand from emu64's handlers):
  - every compiled vertex, through its joint's matrices, equals dl_G_VTX's and set_position's results, for shared loads, nonshared groups and nonshared vertices in shared groups;
  - G_POPMTX's stale NONSHARED matrices and stale `model_view_mtx`, and a vertex drawn under two matrices;
  - each section's material equals the materials object's for the same commands run one by one, a G_QUAD after a state command included;
  - each CPU draw case equals set_position's, a vertex used again after it moved included;
  - calls and their returns, a return under a G_TEXTURE_GEN the called list changed, jumps, G_BRANCH_Z through G_RDPHALF_1, and lists and vertices through segments;
  - G_CULLDL culled and not, at the bottom and nested;
  - the list stack's overflow, the pop below 0, an abort and the bound, each counted;
  - a transient list's draws as CPU draws; a GX list reaching the visitor;
  - view changes at each of their commands.
- **Docs:** rendering.md (Retained models, the emu64 paragraph).

#### Step 5: emu64's recorder

- **Does:** step 4b's visitor: each task's events become instances, transforms, normal matrices, lights, views and frame meshes.
- **Files:** in `kits/emu64`: `include/sonar/emu64/gfx.h`, `include/sonar/emu64/material.h`; `src/material.cpp`, `src/compile.hpp`, `src/compile.cpp`, `src/replay.hpp`, `src/replay.cpp`; new `src/record.hpp`, `src/record.cpp`; `CMakeLists.txt`; `tests/material_test.cpp`, `tests/compile_test.cpp`, `tests/replay_test.cpp`, new `tests/record_test.cpp`.
- **Declarations:**
  - `gfx.h` gains `#define SL_EMU64_TAG_OWNER 0x53u`: a G_NOOP whose tag (w0 bits 16 to 23, as `Gnoop` reads it) is 0x53 opens the owner in its w1, and one with w1 0 closes the innermost. emu64's `dl_G_NOOP` only logs an unknown tag, so a marker changes nothing it draws. Markers are written only into the frame's own lists (step 6g).
  - `sl_emu64_draw_material` gains `uint8_t normal_matrices;`: bit n, generator n reads the normal (texture_gen), a subset of `texture_matrices`.
  - `compile.hpp`: `Op::owner`, a G_NOOP of that tag; every other G_NOOP stays `Op::nothing`. A model ends before an owner operation, and before G_MOVEMEM's G_MV_LIGHT and G_MOVEWORD's G_MW_NUMLIGHT and G_MW_LIGHTCOL, which change the lights, besides 4a's model ends.
  - `replay.hpp`: `JointMatrices` gains `uintptr_t address`: for a current capture, the address (after seg2k0) of the model-view G_MTX that last set the stack's top, kept per level so a pop gives back the level below's; for a nonshared capture, that of the G_MTX that last loaded GX's NONSHARED; 0 where none has since reset. `Visitor` gains `virtual void owner(const Replay& replay, uint64_t owner);`, called where the owner operation runs, 0 closing.
  - `record.hpp`, internal: `struct RecordCounts { uint32_t views_over, stray_closes, open_owners, singular_views, empty_tiles, refused; };` and `class Recorder final : public Visitor`, made on a frame being recorded and the textures, with `finish()`, which closes the owners left open, each counted in `open_owners`, and `counts()`.
- **Behavior:**
  - **Spaces:** V is emu64's position matrix, which holds the camera (Animal Crossing multiplies its look-at into the projection with `G_MTX_MUL`, which emu64 copies into `position_mtx`). Everything is recorded in world space under a view whose camera is V, so that core's view-space values are GX's: a joint's world matrix is V⁻¹ times its position matrix; its normal matrix (`sl_xform_set_normal`) is V3⁻¹ times its capture's normal matrix, the stale one after a pop as the capture keeps it, so the view's rotation times it gives GX's `normrows(W3)`; a light sits at V⁻¹ · L. V3 is V's 3x3 with column 3 zero. A V that cannot be inverted is counted (`singular_views`) and replaced by the identity everywhere, the view's camera included.
  - **Views:** a view's camera is V and emu64's projection with GX's depth moved to core's (row 2 plus row 3, as `sl_gxf_projection` does); its viewport is emu64's `GXSetViewport` arguments, near and far as given, and its scissor `GXSetScissor`'s, in the game's logical pixels, on `SL_TARGET_MAIN`, with id 0, no clears and anchor 0. A viewport of negative width or height is turned upright with the projection's row 0 or 1 negated. A view is appended before the first draw after a projection, viewport or scissor change or after an NDC view, so a change nothing draws under makes none; a change appends a view even when its values equal the last one's. Rectangles draw in an NDC view: the identity camera view, `ortho_mtx`'s projection (`C_MTXOrtho(1, -1, -1, 1, -1, 1)`) converted the same way, and the current viewport and scissor, appended before the first rectangle after a change or a 3D draw; it is keyed by the viewport and scissor alone. A view whose viewport or scissor has no area takes no draws, as core would read a width of 0 as the whole target. Past `max_views`, the zero handle is counted (`views_over`) and its draws are dropped; the port raises `max_views` to 256 (step 6g).
  - **Instances:** an instance's model is its program model's; its joints are transforms, a section is skipped (`SL_SECTION_SKIP`) when its material is the zero handle or `cull_all`, and otherwise takes its material, `params`, a binding of tile n (`sl_emu64_bind_tile`) for each bit n of `textures` (the zero binding, not counted, where the tile cannot be bound), its texture matrices and the current lights.
  - **Transforms:** a joint's transform is recorded the first time its key, its address with its two matrices and V, appears under the owner (or in the frame, outside owners), and reused for the key after that, so one transform never carries a repeated id. Joints blend decomposed (flags 0). A texture matrix is `texture_mtx[n]` for each bit n of `texture_matrices`, times V3 where bit n of `normal_matrices` is set, as the section's normals reach the generator in world space; it is recorded with `SL_XF_LERP` and is entry n of `texture_xforms`.
  - **Lights:** each instance section and CPU draw takes `light_count` lights, the current ones; the recorder records them anew when the count, a slot in use, V or the stretch between owner markers differs from the set it last recorded, so each owner's lights take its own ids. When one is refused, the sections and CPU draws that take them are dropped until the lights are recorded anew. A light's transform, recorded with `SL_XF_LERP`, has translation V⁻¹ · L, column 2 V3⁻¹ · D and columns 0 and 1 zero, where L is the slot's position and D, angle and distance coefficients are dirty_check's: for a slot with `kc`, D (1, 0, 0), angle (0, 0, 0) and distance (kc, k1, kq); otherwise D 0, angle (1, 2, 3) and distance (4, 5, 6). Its color is the slot's.
  - **CPU draws:** a frame mesh of POSITION FLOAT3, NORMAL FLOAT3, COLOR UNORM8X4 and TEXCOORD FLOAT2 triangles, its positions V⁻¹ times the CPU vertices' and its normals V3⁻¹ times theirs, drawn with no transform, and its material, bindings, texture matrices and lights as a section's; skipped as a section is.
  - **Rectangles:** a frame mesh of two triangles, (v0, v1, v2) and (v0, v2, v3), drawn with no transform in the NDC view. Its corners and coordinates are draw_rectangle's and fill_rectangle's (emu64.c 2889 to 3050) with emu64's aflags 0, read from the rectangle's commands, `texture_state()` (its othermode high and texture adjust mode) and `tile_state()` of the command's tile, at z 0: POSITION FLOAT3, and TEXCOORD FLOAT2 for G_TEXRECT; a fill rectangle's vertices are its positions alone, a stride of 12. A G_TEXRECT whose tile has a width or height of 0 is counted (`empty_tiles`) and not drawn.
  - **Draws:** a frame mesh's draw takes its class and flags from the material as 4a's sections do, and color (1, 1, 1, 1), which combiner materials ignore; it has class `SL_DRAW_CLASS_UNKNOWN` and flags 0, and as it has no transform core never matches it to blend its params.
  - **Ids:** the recorder gives every id itself, `SL_ID(owner, k)` with the innermost open owner and its own counts, which equal what core gives id 0, so nothing depends on core's counters; outside every owner every id is 0, and the draws have no identity and draw unblended, as core gives them. Each count starts at 0 when an owner opens, as core's do, and advances for an event that is dropped, so a drop shifts no later id.
    - instances: k counting the owner's instances in recording order;
    - transforms: k counting the owner's joint keys in order of first appearance and its lights' transforms, in one count, as core keeps transforms and lights' transforms in one id space;
    - frame meshes: k counting the owner's CPU draws and rectangles in one count, as core keeps frame meshes in one id space;
    - texture matrices: `SL_ID(instance id, section × 16 + n)` for an instance's, and `SL_ID(frame mesh id, n)` for a CPU draw's; none when that id is 0.
  - **Owners:** an owner operation calls `sl_owner_begin` with w1, or `sl_owner_end` for w1 0; a close with none open is counted (`stray_closes`) and ignored. An open whose scope the recorder cannot hold is dropped with its close.
  - **GX lists:** the replay counts them; they draw nothing until step 10 moves their source off GX.
  - **Refusals:** a zero handle or a refusal from core is counted (`refused`) and what needed it is dropped.
- **Leaves out:** the port's glue and program (steps 6f and 6g); merging; view ids, clears and anchors past these defaults (step 9); marker sites besides `Actor_draw`, which step 9 adds where its snap count shows them.
- **Proof** (`kit_emu64`, on the null sink, values worked by hand from emu64.c):
  - a scene inside owner markers recorded at two ticks with moved joints keeps every instance, transform, light and frame mesh id, and the second tick's resolved frame counts no snaps;
  - its lighting equals emu64's: for a joint, the view's rotation times its normal matrix times a normal equals `normrows(W3)` times it, and V times a light's transform gives L and D;
  - a joint reused by its key is recorded once; draws outside markers have id 0; a stray close and an owner left open are counted;
  - a menu's orthographic projection becomes its own view, and a rectangle after a 3D draw an NDC view;
  - a texture rectangle's and a fill rectangle's corners and coordinates, in copy mode and not;
  - the frame hash, with integer owners, is the same over two recordings and equals a pinned value, the one value the test takes from a run, as `sweep_tick30_test` pins its own;
  - the compiler's owner operation and its model ends, the replay's owner event and joint addresses after a push, a pop and a NONSHARED load, and `normal_matrices`.
- **Docs:** rendering.md (Retained models, the recorder paragraph); time-and-interpolation.md (owner markers and derived ids).

#### Step 6a: emu64's entry points on the kit

- **Does:** one object holds the kit's materials, textures, static ranges, program cache and replay, and records a task into a frame, for the port's glue to call from emu64's entry points (step 6g).
- **Files:** in `kits/emu64`: new `include/sonar/emu64/emu64.h`, new `src/emu64.cpp`; `src/compile.hpp`, `src/compile.cpp`; `src/replay.hpp`, `src/replay.cpp`; `src/record.hpp`, `src/record.cpp`; `CMakeLists.txt`; new `tests/emu64_test.cpp`, new `tests/emu64_c.c`.
- **Declarations** (`emu64.h`, which includes `gfx.h` and `sonar/render.h`):

  ```c
  typedef struct sl_emu64 sl_emu64;
  #define SL_EMU64_VALIDATE 0x1u /* every use of a program hashes its ranges again (step 4a) */
  typedef struct sl_emu64_stats {
      uint64_t compiles;   /* lists compiled, again included */
      uint64_t recompiles; /* of those, after a write or a changed hash */
      uint64_t vertex_holes, list_holes; /* replayed: G_VTX read at replay, and lists compiled transiently */
      uint64_t cpu_draws;      /* draws worked out on the CPU, as set_position draws them (step 4a) */
      uint64_t refused;        /* step 4's other counts: aborts, bounds, stack overflows, loads past 127 */
      uint64_t view_overflows; /* views past max_views */
      uint32_t programs;       /* alive */
      uint32_t instances;      /* recorded by the last task */
  } sl_emu64_stats;
  /* Its own materials and textures objects, as emu64_init leaves them. NULL when out of memory. */
  SL_API sl_emu64* sl_emu64_create(uint32_t flags);
  SL_API void sl_emu64_destroy(sl_emu64* emu);
  /* Lists and vertices in [begin, end) are static: the executable's read-only and initialized
     data, and each range emu64_texture_cache_data_entry_set registers. */
  SL_API void sl_emu64_static_range(sl_emu64* emu, const void* begin, const void* end);
  /* The game wrote static data in [begin, end): programs that read it compile again at their next use. */
  SL_API void sl_emu64_written(sl_emu64* emu, const void* begin, const void* end);
  /* emu64_init then emu64_taskstart: records the lists from gfx on into frame. */
  SL_API void sl_emu64_task(sl_emu64* emu, sl_frame* frame, const sl_emu64_gfx* gfx);
  /* The owner is gone: sl_xform_forget(owner) before the next task. */
  SL_API void sl_emu64_forget(sl_emu64* emu, uint64_t owner);
  /* emu64_refresh: every program hashes its ranges again at its next use. */
  SL_API void sl_emu64_refresh(sl_emu64* emu);
  SL_API void sl_emu64_get_stats(const sl_emu64* emu, sl_emu64_stats* out);
  ```

  Internal: `ProgramCache` gains `void set_validate(bool on)`, under which `find` hashes a kept program's ranges at every find, not once per generation, and `uint32_t recompiled() const` and `uint32_t transients() const`, the counts below. `ReplayCounts` gains `holes` and `cpu_draws`; `RecordCounts` gains `instances`.
- **Behavior:**
  - **Create** makes the textures (`sl_emu64_textures_create`), the materials on them, the static ranges, the program cache and the replay, and sets the cache's validation under `SL_EMU64_VALIDATE`; other flag bits are ignored. NULL when any part fails, with what it made released. The render module must be running, as the materials' and textures' own creates need it. **Destroy** releases them in the reverse order, before the render module stops; NULL is ignored.
  - **Static ranges and writes:** `sl_emu64_static_range` adds [begin, end) to the static ranges, and `sl_emu64_written` marks it written in the cache (`mark_written`); an empty or NULL range is ignored, and a range the ranges cannot hold, out of memory, is counted in `refused`. A range added after a list compiled transiently makes it static at its next compile, as a transient program compiles at each find.
  - **Task:** for a NULL emu, frame or gfx nothing happens. Otherwise, in order: the queued owners are forgotten (below); `sl_emu64_materials_frame` and `sl_emu64_textures_frame` start a frame, a task being one of emu64's frames; `sl_emu64_materials_reset`, `sl_emu64_textures_reset` and the replay's reset, emu64_init; a recorder on frame and the textures; the replay runs gfx through it, emu64_taskstart, a run that fails out of memory counted in `refused`; the recorder's `finish`; then the stats take the run's counts. The task neither begins nor submits the frame.
  - **Forget** queues an owner, 0 ignored; the next task calls `sl_xform_forget` for each queued owner in the order queued, before it records, a call core refuses counted in `refused`. An owner the queue cannot hold, out of memory, is forgotten at once.
  - **Refresh** is the cache's `rehash`.
  - **Stats,** from create on, except the last two:
    - `compiles`: the cache's compiles, transient programs included;
    - `recompiles`: compiles of a (list, G_TEXTURE_GEN at entry) the cache held and dropped, by a write or a changed hash; the cache counts it in `recompiled()`, keeping the dropped keys until they compile again;
    - `vertex_holes`: vertex hole operations the replay ran (`ReplayCounts::holes`); `list_holes`: transient programs compiled (`transients()`);
    - `cpu_draws`: CPU draws the replay ran (`ReplayCounts::cpu_draws`), not those a compile counted;
    - `refused`: the replay's `aborts`, `bounds`, `list_overflows` and `past_entries`, the recorder's `refused`, and the kit's own above;
    - `view_overflows`: the recorder's `views_over`;
    - `programs`: the programs the cache keeps, transient ones not;
    - `instances`: the instances core took in the last task (`RecordCounts::instances`).
    `sl_emu64_get_stats` ignores a NULL out and zeroes out for a NULL emu.
- **Leaves out:** the port's glue and program, `max_views` and owner markers at `Actor_draw` (steps 6f and 6g); merging (step 7); import-time compiling (step 8); presentation features (step 9); J2D and EFB copies (step 10).
- **Proof** (`kit_emu64`, on the null sink, each frame begun and submitted by the test):
  - a static list run in two tasks compiles once: `compiles` 1, `programs` 1;
  - `sl_emu64_written` over its commands compiles it again at the next task (`compiles` 2, `recompiles` 1), and a write elsewhere does not;
  - a changed vertex in its static range is drawn stale until `sl_emu64_refresh`, after which it compiles again and `recompiles` counts; under `SL_EMU64_VALIDATE` it compiles again at the next task without a refresh;
  - a list in a range added by `sl_emu64_static_range` compiles with models, and the same list outside every range transiently, counted in `list_holes`;
  - `sl_emu64_forget`: of two owners drawn in three frames, the forgotten one's instance does not match in the frame after the forget (`SL_SNAP_FORGET`) and the other's does;
  - a vertex hole, a CPU draw, an abort and a view past `max_views` each count once; `instances` gives the last task's alone;
  - NULL arguments do nothing;
  - `emu64_c.c` compiles `emu64.h` as C.
- **Docs:** rendering.md (Retained models, the emu64 paragraph: the entry points and stats).

#### Steps 6b to 6n: from packages to the first goldens

Step 6 was one row, "port glue and a runnable program", until 6a took the kit's entry points. The rest is thirteen steps, in this order, each specified in a document change of its own before it starts. The port's `port` branch at 8404023e links no executable yet and has no DVD, VI, PAD or GX symbols; its `port-old` branch had them through adapters on the disc image and the GX front end, and is a record of what the port needs, never a source. Disc data reaches the game through the importer's packages from the first frame on, with no converters at load as an interim. The SDK's own GX units serve only the files `seam-policy.toml` lists and the differential test; emu64 in the program is the kit. VI and PAD are kits of their own, for any GameCube port ([decisions.md](decisions.md) D44).

The program's step, once one row, is four. Linking the game showed 144 undefined symbols (DVD 17, VI 12, PAD 10, GX 97, and 8 others) and 13 of the SDK's 21 GX units not compiling on the host. Booting showed that deterministic time stops while the tick thread sleeps, which boot does for 2.5 seconds (`boot.c:262`). So time comes first, then the program running to play's first frame with emu64's entry points doing nothing, then the kit behind them, then the seam.

**6b: packages,** specified in full in [Step 6b](#step-6b-packages) below.

**6c: Animal Crossing's importer, for Town's first frame,** specified in full in [Step 6c](#step-6c-animal-crossings-importer-for-towns-first-frame) below.

**6d: `kits/vi` and `kits/pad`,** specified in full in [Step 6d](#step-6d-kitsvi-and-kitspad) below.

**6e: time while every game thread waits,** specified in full in [Step 6e](#step-6e-time-while-every-game-thread-waits) below.

**6f: the port's program, to play's first frame,** specified in full in [Step 6f](#step-6f-the-ports-program-to-plays-first-frame) below.

**6g: emu64 on the kit,** specified in full in [Step 6g](#step-6g-emu64-on-the-kit) below.

**6h: the GX seam,** specified in full in [Step 6h](#step-6h-the-gx-seam) below.

**6i: frame captures,** specified in full in [Step 6i](#step-6i-frame-captures) below. The differential test was one step; its comparison, which is core's and any port's, comes first.

**6j: the emu64 differential test,** specified in full in [Step 6j](#step-6j-the-emu64-differential-test) below.

**6k: a window,** specified in full in [Step 6k](#step-6k-a-window) below. Goldens need the presenter on the main thread and the game off it, and a player needs to see the game, so the window comes first.

**6l: the game's sound,** specified in full in [Step 6l](#step-6l-the-games-sound) below. Step 6k's first window run with sound crashed in the game's own sound engine within seconds of boot: jaudio_NES's sequence player read a command no sequence holds (`MK_load` with table type 209, then `__Link_BankNum` on no table, `track.c` and `system.c`). No run had reached that engine before: headless runs never start sound, and the AI/DSP glue's tests (`ac_ai_dsp_port`, `ac_audio_port`) drive the glue, not the game's sequences. So 6k ships without sound, and this step brings it up.

**6m: the boot jingle,** specified in full in [Step 6m](#step-6m-the-boot-jingle) below. The jingle at the Nintendo logo is not the sequenced engine's: it is JAudio1's (`Jaq_*`, `bankdrv.c`, `waveread.c`), the only use the game makes of the DSP's channels, from a sequence, a bank and a wave set linked into the executable (`game64_dummy.c_inc`), and its samples, `nintendo_hi_0`, linked in too (`BootSound`). Its formats, IBNK and WSYS, are JAudio1's, which other GameCube games share (Pikmin, Luigi's Mansion, Super Mario Sunshine), so their converter is sonarlib's, beside `kits/jaudio`, and the port only calls it. Step 6f's edit keeps the jingle off until then.

**6n: the first port goldens,** specified in full in [Step 6n](#step-6n-the-first-port-goldens) below ([validation.md](validation.md), Port goldens). Frames from boot, keyed by game events, compared with Dolphin's at 1x with enhancements off.

- **Decided (2026-11-06):** Dolphin is `dolphin-emu-nogui` built from upstream's tag 2609, outside both repositories, run with `-p headless` and PNG frame dumps. The first goldens are no-input boot frames up to play's first frame, with a fixed clock and memory card on both sides and no movie; input replays are a later step. Frames are keyed by game events, not ticks: Dolphin's DVD reads take time and the port's do not, so the same frame falls at different ticks (the port shows the Nintendo logo for 335 frames, Dolphin for about 465). The keys are game variables, read in Dolphin through upstream's MemoryWatcher at addresses from the decomp's symbols, the REL's through the OS module list, and natively in the port; `tools/capture` proves its mapping from dumped PNG to key. The scenes: the boot logo's fade-in frames, a held frame, the first fade-out frames, and play's first frames. The goldens are made by the test: the port's `ctest` runs `tools/capture` with Dolphin and the player's disc and caches the PNGs in the build tree, keyed by Dolphin's version, the disc's SHA-1 and the capture settings, and the test is skipped without Dolphin or the disc. Nothing derived from the game is committed ([porting-model.md](porting-model.md), Bring your own game).

#### Step 6b: packages

- **Does:** the generic half of importing ([porting-model.md](porting-model.md), Import; [decisions.md](decisions.md) D16). `sl-schema` turns a schema, the console layout of a game's structures, into C converters to and from the port's own structures. `sonar::import` reads a disc, runs a port's conversions, reuses what an earlier run made, and writes one package with its provenance. `fs` mounts a package, and `sl-package` lists, verifies and extracts one. A port's importer is a host program of the port's, built with sonarlib's tools (`SONAR_BUILD_TOOLS`), that links `sonar::import` and the converters (step 6c); the player's disc goes through `sl-disc verify` first, then the importer, and the program mounts the package as `game:` (step 6f). Descriptions are written by hand from the decompilation's headers.
- **Files:** new `tools/schema/main.cpp`, `schema.hpp`, `schema.cpp` (`sl-schema`); new `tools/import/include/sonar/import.h`, `tools/import/import.cpp` (`sonar::import`); new `tools/package/main.cpp` (`sl-package`); `tools/CMakeLists.txt`; `cmake/SonarTools.cmake` (`sonar_add_schema`); new `src/core/fs/package_format.hpp`, `package_format.cpp`, `package_mount.cpp`; `src/core/fs/mount.hpp`, `file_system.cpp`; `include/sonar/fs.h`; `src/core/CMakeLists.txt`; `CMakeLists.txt` (`SONAR_BUILD_TOOLS`'s description); `formats/disc/tests/disc_test.cpp`, whose `make_image` moves to new `formats/disc/tests/disc_image.hpp`; new `tests/unit/tools/schema_test.schema`, `schema_test.h`, `schema_test.cpp`, `schema_c.c`, `schema_cxx.cpp`, `import_test.cpp`, `import_c.c`, new `tests/unit/core/fs_package_test.cpp`; `tests/CMakeLists.txt`. `sl_mount_desc`'s two new members are spelled out, as `NULL, 0`, in the existing positional initializers that `-Wmissing-field-initializers` would otherwise fail: `examples/tick30/scene.c`, `tests/unit/core/dump_test.cpp`, `tests/unit/core/fs_test.cpp` and `src/core/fs/file_system.cpp`.
- **The schema.** A `.schema` file is UTF-8 text: `#` to the end of a line is a comment, tokens are separated by blanks, numbers are decimal or `0x` hexadecimal.

  ```
  struct ArcHeader size 0x20 type "SArcHeader"    # console name, console size in bytes, the port's C type
      u32  signature      0x00
      u32  file_length    0x04
      ptr  nodes          0x08                    # a console pointer or offset, kept for the game to relocate
      ptr  owner          0x0C null               # set by the game at run time
      u8   name[16]       0x10 bytes              # copied as they are
  end
  struct Node size 0x24 type "SNode"
      ArcHeader header    0x00                    # a structure declared earlier, by its console name
      bits u32 0x20 { kind:4 count:12 index:16 }  # from the most significant bit
  end
  ```

  - A field line is `<type> <member>[<n>]... <offset> [<policy>]`: the console field at `<offset>` from the structure's start goes to the port structure's member `<member>`, by name, so the port's compiler lays out the host side and a member the schema names wrongly fails the build.
  - Types: `u8 s8 u16 s16 u32 s32 u64 s64 f32 f64`, read in the console's byte order (big-endian) and assigned to the member, which converts them to its own type, so an enum is its integer width; a structure declared earlier in the file, by its console name; `ptr`, 4 bytes.
  - `[n]` makes an array of n, outermost first; elements follow each other at the element's console size.
  - Policies: `bytes`, on `u8` and `s8` arrays only, copies the bytes as they are. On `ptr`, `offset` (the default) keeps the value, widened, in a pointer-wide member, a pointer or `uintptr_t`, for the game's own relocation to add its base ([porting-model.md](porting-model.md), Data), and `null` leaves 0, for pointers the game sets at run time.
  - `bits <type> <offset> { <member>:<width> ... }` reads one unsigned field of an integer type and gives its bits to the members in order from the most significant bit, as the console's compiler allocates bitfields. Each member takes its bits unsigned. Bits past the last member are padding.
  - Errors, each with its line and nothing written: a field past `size`; two fields over one byte; a type or structure not declared before; a policy on the wrong type; bits past their field's width; a member named twice; a structure named twice; a malformed line.
- **Generated C** (`sl-schema <in.schema> -o <out.c> -H <out.h> --prefix <p> [--include <header>]...`):
  - for each structure, `void <p>_<Name>_from_console(<type>* dst, const void* src)`: zeroes `*dst`, so padding and members the schema does not name are 0, then assigns each field. Every assignment converts to the member's type explicitly, so enum members build as C++ and narrowing passes `-Wconversion`: through `static_cast<std::remove_reference_t<decltype(member)>>` in C++ (`reinterpret_cast` for a `ptr` member, since an integer becomes a pointer), `(__typeof__(member))` in C under GCC and Clang, and no cast in other C compilers;
  - and `int <p>_<Name>_to_console(void* dst, const <type>* src)`: writes the structure's `size` bytes, padding and `null` pointers as 0, `offset` pointers as their members' values. It returns 0, with dst's contents unspecified, when an `offset` member's value does not fit in 32 bits, and 1 otherwise;
  - `#define <P>_<NAME>_CONSOLE_SIZE`, with `<P>` and `<NAME>` upper-cased;
  - static assertions that each array member has the schema's count, each `bytes` member its size, and each `ptr` member is pointer-wide;
  - includes of the given headers and `sonar/base/endian.h`.

  The output is the same bytes for the same input, and it builds as C and as C++. `sonar_add_schema(<target> <schema> PREFIX <p> [INCLUDES <headers>...])` runs `sl-schema` into the build tree whenever the schema changes and adds the output to the target, compiled as C; like `sonar_add_symbol_manifest`, it needs the tools in the build. `sonar::import` is a static library in `tools/import`, linking `sonar::fmt_disc` and core's internals for the package format. None of the three is installed.
- **Declarations** (`sonar/import.h`, C, for host programs):

  ```c
  typedef struct sl_import sl_import;
  typedef struct sl_import_output sl_import_output;
  typedef struct sl_import_desc {
      const char* source;  /* a disc image formats/disc opens, or a directory in sl-disc's extracted layout */
      const char* output;  /* the package to write; its directory is created if missing */
      const char* cache;   /* the directory of reusable outputs; created if missing */
      const char* importer; /* the port importer's id: 1 to 31 characters of a-z, 0-9, '_', '-' and '.' */
      uint32_t importer_version;
  } sl_import_desc;
  typedef struct sl_import_input {
      const char* path;      /* a file on the disc, found without regard to ASCII case */
      uint64_t offset, size; /* size 0: to the file's end */
  } sl_import_input;
  /* Writes the entry's bytes through sl_import_write. inputs[i] holds sizes[i] bytes of input i. */
  typedef sl_result (*sl_import_convert_fn)(void* user, const void* const* inputs, const size_t* sizes,
                                            sl_import_output* out);
  typedef struct sl_import_entry {
      const char* path; /* the entry's path in the package */
      const sl_import_input* inputs;
      uint32_t input_count;
      const char* recipe;      /* the conversion's name, 1 to 63 characters, as for importer */
      uint32_t recipe_version; /* bumped whenever the conversion's code changes what it writes */
      sl_import_convert_fn convert;
      void* user;
  } sl_import_entry;
  typedef struct sl_import_stats {
      uint32_t entries, converted, reused;
      uint64_t package_size;
  } sl_import_stats;
  SL_API sl_result sl_import_begin(const sl_import_desc* desc, sl_import** out);
  SL_API sl_result sl_import_add(sl_import* imp, const sl_import_entry* entry);
  SL_API sl_result sl_import_write(sl_import_output* out, const void* data, size_t size);
  /* Writes the package and frees imp. stats may be NULL. */
  SL_API sl_result sl_import_finish(sl_import* imp, sl_import_stats* stats);
  /* Frees imp, writing nothing. NULL is ignored. */
  SL_API void sl_import_abort(sl_import* imp);
  ```

  `fs.h` gains `#define SL_MOUNT_PACKAGE 0x8u` and, at the end of `sl_mount_desc`, `const char* importer; uint32_t importer_version;`, read only with `SL_MOUNT_PACKAGE`.
- **The package format** (`src/core/fs/package_format.hpp`, which the writer and the mount share; every integer little-endian, offsets from the file's start):
  - **Header,** 128 bytes at 0:
    - 0: `u8[8]` magic `"SLPACK\x1A\n"`;
    - 8: `u16` format version 1; 10: `u16` header size 128; 12: `u32` flags 0;
    - 16: `u8` pointer size, 17: `u8` `long` size, 18: `u8` byte order (1, little), 19: `u8` 0. These three are the ABI of the importer's build, which laid out the converted structures;
    - 20: `u32` importer version; 24: `u32` entry count; 28: `u32` entry size 48;
    - 32: `u64` file size;
    - 40: `u64` names offset; 48: `u64` names size;
    - 56: `u64` provenance offset; 64: `u64` provenance size;
    - 72: `u64` tables hash: `sl_hash64` (XXH3-64), seed 0, of the entry table, names and provenance;
    - 80: `char[32]` importer id, NUL-padded;
    - 112: `u64` 0; 120: `u64` header hash, `sl_hash64`, seed 0, of bytes 0 to 119.

    Bytes 0 to 11 and 120 to 127 keep their meaning in every format version.
  - **Entry table** at 128, in byte-wise order of the entries' paths. Each entry is 48 bytes: `u64` name offset, `u32` name length, `u32` flags 0, `u64` data offset, `u64` data size, `u64` data hash (`sl_hash64`, seed 0), `u64` 0.
  - **Names** follow the table: each path NUL-terminated, in table order. A path is in the form `fs` normalizes a path inside a mount to ([fs.h](../include/sonar/fs.h), Virtual paths), and no two paths are equal under ASCII case folding.
  - **Provenance** follows the names, as UTF-8 lines, each field separated by a tab:
    - the first line: `source`, the disc's ID, its disc number and its revision;
    - then, for each entry in table order: `entry`, its path, its recipe and its recipe version;
    - then one `input` line per input: the disc path as found, the offset, the size and the SHA-1 of the bytes in hex. Numbers are decimal; the disc number is as the header stores it, 0 for the first disc.
  - **Data:** each entry's data starts at the first multiple of 32 at or after the end of the one before it; the first starts after the provenance. Data is in table order. Gaps are zero bytes, and the file ends where the last entry's data ends.
- **Behavior:**
  - **Begin** checks the desc. The source is an image when it is a file and a directory otherwise: the directory's `sys/boot.bin` gives the disc header and `files/` the disc's files. Begin creates the cache directory. It returns `SL_ERROR_INVALID_ARGUMENT` for a bad desc, `SL_ERROR_NOT_FOUND` for a missing source, and `SL_ERROR_IO` for an image formats/disc refuses or a directory whose `sys/boot.bin` is missing or not a disc header (`sl_disc_identify`). The output's directory is created at finish, so begin and abort leave no output behind.
  - **Add,** in order:
    1. It normalizes the entry's path. It refuses (`SL_ERROR_INVALID_ARGUMENT`) a path `fs` would refuse, a path equal under folding to one added before, a path equal under folding to a directory of one added before or with a directory equal under folding to one added before (so no path is both a file and a directory), a path or found input path with a byte below 0x20, which provenance lines cannot hold, a missing convert, a bad recipe, and an input range past its file's end. A missing input file is `SL_ERROR_NOT_FOUND`.
    2. It reads the inputs.
    3. Its key is the SHA-1 of the importer id and a NUL, its version as a little-endian `u32`, the three ABI bytes, the recipe and a NUL, its version as a `u32`, the input count as a `u32`, and each input's size as a `u64` followed by its bytes.
    4. A cache file `<cache>/<key in hex>` whose stored `sl_hash64` matches its bytes is reused (`reused`). Otherwise convert runs and its writes, concatenated, become the entry's bytes (`converted`), stored as the 8-byte little-endian hash and the bytes, written atomically. A cache file that fails its hash is converted again and replaced.
    5. A convert that fails, or writes after an earlier write failed out of memory, fails the add with its result.

    After a failed add, refusals included, finish returns that first failure and writes nothing. The add's inputs and outputs are not kept in memory past the call.
  - **Finish** writes the package from the cache files, in the format above, to `<output>.tmp`, syncs it, renames it over the output and syncs the directory. It checks each cache file's hash again, and a mismatch fails it with `SL_ERROR_IO`. An import with no entries writes a package with none. On any failure the temporary file is removed and the output is left as it was. **Abort** removes nothing but its own temporary file.
  - **Determinism:** the same source bytes, desc and entries, added in any order, give the same package bytes, whether the outputs were converted or reused.
  - **Mount** with `SL_MOUNT_PACKAGE`: host_path names a package file; a directory there is `SL_ERROR_NOT_FOUND`, as a file is to a host-directory mount. The mount strips `SL_MOUNT_PACKAGE` before choosing its backend.
    - `SL_MOUNT_WRITABLE` or `SL_MOUNT_CREATE` with it, a NULL importer, or one that is not a valid id, is `SL_ERROR_INVALID_ARGUMENT`. A missing file is `SL_ERROR_NOT_FOUND`.
    - **Damaged files** are `SL_ERROR_IO`: a bad magic or header hash; a file size unequal to the header's; a bad tables hash; a structure past the file; entries out of order, equal under folding or not normalized; an entry's path equal under folding to another's directory; a gap, flag or reserved field that is not zero.
    - **Version mismatches** are `SL_ERROR_VERSION_MISMATCH`, checked after the header hash: a newer format version; another importer id or version than the desc's; another ABI than the running build's.
    - Entries are files and the prefixes of their paths are directories, the root included. Opening a directory is what it is on a host-directory mount. `SL_MOUNT_CASE_INSENSITIVE` finds an entry under folding.
    - Each entry's data hash is checked at its first open in the mount, and the result is kept: a mismatch is `SL_ERROR_IO` from that open and every later one.
    - Reads are positional into the file, which the mount keeps open, from any thread. Writes, removals, new directories and atomic writes are `SL_ERROR_UNSUPPORTED`, and so is `host_path`.
  - **`sl-package`:**
    - `list <package>` prints the header's importer, version and ABI, and each entry's path, size and hash; with `--provenance`, also each entry's recipe and inputs;
    - `verify <package>` checks everything the mount checks but the importer's id and version, which it has no desc to compare with (it checks only that the id is well formed), and every entry's data hash, and exits 1 at the first failure, naming it;
    - `extract <package> <directory>` writes each entry as a file.
- **Leaves out:**
  - schemas made from DWARF or headers, until a port's game has DWARF to read; unions and variable-length data, which a port's convert code handles; signed bitfield members;
  - `sonar/legacy_endian.h`, until game code first converts run-time data (saves), since converters use base's `endian.h`;
  - a `LANGUAGE` option on `sonar_add_schema` for structure headers only a C++ compiler reads, until a C++ game's importer needs one;
  - compression, memory mapping, more than one package per mount, entries made from other entries, parallel conversion, pruning the cache, packages for another ABI than the importer's build;
  - Animal Crossing's importer and the build steps that verify, import and mount (steps 6c and 6f); mods' packages ([decisions.md](decisions.md) Q16); the shader bake's package.
- **Proof:**
  - **`tools_schema`** (`schema_test.cpp` on the converters `sl-schema` generates from `schema_test.schema` into `schema_test.h`'s structures):
    - console bytes worked out by hand convert field by field for every type: each width signed and unsigned, `f32` and `f64`, arrays, nested arrays, structures inside structures, `bytes`, bits, `ptr` with `offset` and `null`; padding and unnamed members come out 0;
    - `to_console` of the result gives the original bytes with padding 0, and returns 0 for an offset past 32 bits;
    - each error above, from a schema given as text to `schema.cpp`'s parser, names its line;
    - two runs of `sl-schema` write the same bytes;
    - `schema_c.c` calls a converter from C, through the generated header; `schema_cxx.cpp` includes the generated `.c` and is compiled as C++ in an object library the test never links, so the same output builds both ways.
  - **`tools_import`** (`import_test.cpp`, on a synthetic disc both as an extracted directory and as an image from `disc_image.hpp`):
    - an import gives a package whose entries are the converts' bytes;
    - a second run into a new output reuses every entry (`converted` 0) and writes the same bytes;
    - changing one input byte converts only the entries that read it;
    - a new recipe version converts only its entries;
    - entries added in another order give the same bytes;
    - a failed convert leaves an existing output unchanged;
    - each refusal above returns its result, a path that would be both a file and a directory included;
    - a damaged cache file is converted again;
    - the provenance lines name each input's offset, size and SHA-1;
    - `import_c.c` compiles `import.h` as C.
  - **`core_fs_package`** (`fs_package_test.cpp`, on packages from `sonar::import`):
    - mounted, an entry reads whole and in parts from several threads;
    - directories list and stat as their entries imply;
    - a case-insensitive mount finds an entry under folding;
    - layered over a host directory, the newer layer wins;
    - each damage above is `SL_ERROR_IO`, an entry under another entry's path included, and each mismatch `SL_ERROR_VERSION_MISMATCH`: a flipped byte in the header, the tables or the padding, another importer id or version, a newer format version, another ABI byte;
    - a flipped data byte fails that entry's open and no other;
    - writes are refused;
    - `sl-package verify` passes the good package and fails each damaged one.
- **Docs:** porting-model.md (Import: the framework as built; Data: the schema's form), platform.md (Files: `game:` and packages), architecture.md (tools; `fs` packages), `fs.h`'s mount comment.

#### Step 6c: Animal Crossing's importer, for Town's first frame

- **Does:** the port's importer, `ac-import`, a host program in ac-decomp-sonar's `port/importer` built with sonarlib's tools, writes the package the game reads from boot to Town's first frame. Each file the game opens on that path is one entry, at the game's own name for it, and the structures the game reads in place are converted to the host's layout and byte order. The path, traced from the source on `port` at 8404023e:
  - `boot.c`'s `main` reads `/COPYDATE` (`:661`) and `/static.str` (`:666`), and mounts `forest_1st.arc` through `JW_Init2` (`jsyswrap.cpp:504`).
  - `main.c`'s `mainproc` mounts `forest_2nd.arc` (`JW_Init3`, `:61`) and `famicom.arc` (`famicom_mount_archive`, `:64`, a `JKRCompArchive`).
  - first_game, second_game and trademark read nothing more from the disc.
  - play's first frame with `SCENE_TITLE_DEMO` reads these files from `forest_1st.arc` through ARAM:
    - `fgdata.bin` (`mFM_SetBlockInfo`, `m_field_make.c:511`);
    - `string_data_table.bin` and `string_data.bin` (`mString_Load_StringFromRom`, `m_string.c:22`, through `mMsg_Get_BodyParam`, `:19`);
    - `tex_boy.bin`, `pallet_boy.bin` and `face_boy.bin` (`m_player_lib.c`).
  - The trace could not rule out the first frame reading villagers' names and messages: `npc_name_str_table.bin`, `message_data_table.bin` and `message_data.bin`, in `forest_2nd.arc`. They are imported too.
  - `foresta.rel.szs` is not read once `LoadLink` is replaced (`boot.c:178`), and `/static.map` is only named.
- **Settled here**, from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **Archives stay whole.** Each `.arc` is one entry: the archive, with its directory converted to the host's layout and byte order, which the game's own JKR code reads as written. No Portability edit is needed.
    - The files cannot be entries of their own. The game mounts archives by name and reads their files through ARAM addresses, adding offsets to them (`JW_GetAramAddress`, `jsyswrap.cpp:433`), and `JKRCompArchive` depends on the directory's order.
    - `SDIFileEntry`'s `mData` (`JKRArchive.h:114`) makes an entry 0x18 bytes on a 64-bit host, against the console's 0x14. So the importer lays the directory out again at the host's sizes, through the game's own structure types, and the file data keeps every offset.
  - **Converted files keep their offsets and sizes.** A file is converted in place in the archive's data: integers change to the host's byte order at the same width.
  - **Byte order:**
    - Texels stay in the console's order, as kits/emu64 reads them.
    - Palettes are in the host's order, since kits/emu64 copies a palette "its entries in the host's byte order" ([texture.h](../kits/emu64/include/sonar/emu64/texture.h)). So the palettes in `pallet_boy.bin` and `face_boy.bin` are swapped.
    - Text and byte strings stay as they are.
  - **Descriptions:**
    - The archive's four structures and `mFM_fg_data_c` are described in `port/importer/ac.schema`, written by hand from the decompilation's headers (`JKRArchive.h:64-155`, `m_field_make.h:281-285`) into the game's own types.
    - Tables of `u32` and runs of `u16` are swapped with base's `endian.h`.
  - **Left to later steps:** audio data and the system font. See Leaves out.
- **Files:**
  - **sonarlib:**
    - `cmake/SonarTools.cmake` (`sonar_add_schema`'s `LANGUAGE`);
    - new `tests/unit/tools/schema_nested.schema`, `schema_nested.hpp`, `schema_nested_test.cpp`;
    - `tests/CMakeLists.txt`;
    - the docs below.
  - **ac-decomp-sonar, branch `port`:**
    - `port/CMakeLists.txt`;
    - new `port/importer/main.cpp`, `import.hpp`, `import.cpp`, `archive.hpp`, `archive.cpp`, `ac.schema`;
    - new `port/tests/import_archive_test.cpp`, `import_disc_test.cpp`, and `import_checks.hpp`, the checks both tests run, defined inline in the header;
    - new `port/README.md`.
- **`sonar_add_schema`'s `LANGUAGE`:**
  - The form is `sonar_add_schema(<target> <schema> PREFIX <p> [LANGUAGE C|CXX] [INCLUDES <headers>...])`. `C` is the default.
  - `CXX` compiles the output as C++, for structure types only a C++ compiler reads, such as a class's nested structure (`"JKRArchive::SDIFileEntry"`).
  - `sl-schema` is unchanged. Its output already builds both ways, its includes come before its `extern "C"` block, and functions with C linkage can take C++ types.
- **The schema** (`ac.schema`): prefix `ac`, `LANGUAGE CXX`, includes `JSystem/JKernel/JKRArchive.h` and `m_field_make.h`.

  ```
  struct ArcHeader size 0x20 type "JKRArchive::SArcHeader"
      u32  signature           0x00
      u32  file_length         0x04
      u32  header_length       0x08
      u32  file_data_offset    0x0C
      u32  file_data_length    0x10
      u32  _14                 0x14    # JKRCompArchive: the part kept in main RAM
      u32  _18                 0x18    # JKRCompArchive: the part kept in ARAM
      u32  _1C                 0x1C
  end
  struct ArcDataInfo size 0x20 type "JKRArchive::SArcDataInfo"
      u32  num_nodes           0x00
      u32  node_offset         0x04
      u32  num_file_entries    0x08
      u32  file_entry_offset   0x0C
      u32  string_table_length 0x10
      u32  string_table_offset 0x14
      u16  nextFreeFileID      0x18
      u8   isSyncIDs           0x1A    # a bool on the host
      u8   _1B[5]              0x1B bytes
  end
  struct DirEntry size 0x10 type "JKRArchive::SDIDirEntry"
      u32  mType               0x00
      u32  mOffset             0x04
      u16  _08                 0x08
      u16  mNum                0x0A
      u32  mFirstIdx           0x0C
  end
  struct FileEntry size 0x14 type "JKRArchive::SDIFileEntry"
      u16  mFileID             0x00
      u16  mHash               0x02
      u32  mFlag               0x04    # attributes in the top 8 bits, the name's offset below
      u32  mDataOffset         0x08
      u32  mSize               0x0C
      ptr  mData               0x10 null
  end
  struct FgData size 0x206 type "mFM_fg_data_c"
      u16  fg_id               0x000
      u16  items[16][16]       0x002
      u8   haniwa_step[4]      0x202 bytes
  end
  ```

  `archive.cpp` asserts two sizes statically:
  - `sizeof(JKRArchive::SArcHeader)` is 0x20, because JKR reads the info block at 0x20 (`JKRAramArchive.cpp:150`, `JKRCompArchive.cpp:97`);
  - `sizeof(mFM_fg_data_c)` is `AC_FGDATA_CONSOLE_SIZE`, because the game counts elements by it (`m_field_make.c:509`).
- **Declarations** (`port/importer`, C++):

  ```cpp
  // archive.hpp
  namespace ac {
  enum class Content : uint8_t { fg_data, u32_table, palettes, face }; // a file's conversion, below
  struct ContentRule {
      const char* name; // a file in the archive's first node of type 'DATA'
      Content content;
  };
  // A console archive as the host's: the layout below, each rule's file converted in place.
  sl_result convert_archive(const uint8_t* console, size_t size, const ContentRule* rules, size_t rule_count,
                            std::vector<uint8_t>& out);
  } // namespace ac

  // import.hpp
  namespace ac {
  inline constexpr const char* importer_id = "ac";
  inline constexpr uint32_t importer_version = 1;
  // Adds the package's entries, the table below, to an import. On a failure, *failed is the path of the entry
  // whose sl_import_add failed.
  sl_result add_entries(sl_import* imp, const char** failed);
  } // namespace ac
  ```

  `main.cpp` runs as `ac-import <source> <package> <cache>`.
- **The package** (importer `ac`, version 1):

  | Entry | Disc file | Recipe | Conversion |
  |---|---|---|---|
  | `COPYDATE` | `COPYDATE` | `copy` 1 | none: text |
  | `static.str` | `static.str` | `copy` 1 | none: strings |
  | `forest_1st.arc` | `forest_1st.arc` | `archive` 1 | the directory; `fgdata.bin` `fg_data`; `string_data_table.bin` `u32_table`; `pallet_boy.bin` `palettes`; `face_boy.bin` `face` |
  | `forest_2nd.arc` | `forest_2nd.arc` | `archive` 1 | the directory; `message_data_table.bin` `u32_table` |
  | `famicom.arc` | `famicom.arc` | `archive` 1 | the directory only |

  Each entry reads its whole disc file. `archive`'s convert takes the entry's rules as `user`. Its version goes up whenever any archive's rules change, or the code changes what it writes. `copy` writes its input as it is.
- **Behavior:**
  - **The console's archive** is read as JKR reads it (`JKRAramArchive::open`, `JKRAramArchive.cpp:122-175`; `JKRCompArchive::open`, `JKRCompArchive.cpp:54-180`), big-endian:
    - `SArcHeader` at 0;
    - the info block at `header_length`, `file_data_offset` bytes long, with its nodes, file entries and string table at their offsets from the block's start;
    - the file data at `header_length + file_data_offset`, `file_data_length` bytes long.
  - **A rule's file** is the entry the game's own lookup finds: in the first node whose `mType` is `'DATA'`, the first of its `mNum` entries from `mFirstIdx` whose name matches, compared as `findTypeResource` compares names (`JKRArchivePri.cpp:73`).
  - **Refusals:**
    - `SL_ERROR_UNSUPPORTED`: the first four bytes are `Yaz0` or `Yay0`, a whole compressed archive. None is expected; a supported disc with one stops the step as a gap.
    - `SL_ERROR_IO`:
      - the signature is not `RARC`;
      - `header_length` is not 0x20;
      - the info block, a table or the file data runs past the file;
      - a node's entries run past the entry table, or an entry's name runs past the string table;
      - a rule's file is missing, is a directory, has the compressed attribute (0x04), or its data runs past the file data;
      - a conversion below finds its file malformed.
  - **The host's archive** (`out`), with every integer in the host's order:
    - **At 0:** `SArcHeader` from `ac_ArcHeader_from_console`. `file_data_offset` becomes the host info block's size, D, and `file_length` becomes the host file's size. The other fields are kept.
    - **At 0x20:** the info block.
      - `SArcDataInfo` sits at 0.
      - The nodes sit at A, `sizeof(SArcDataInfo)` rounded up to 32: `num_nodes` of `SDIDirEntry`.
      - The entries sit at B, the end of the nodes rounded up to 32: `num_file_entries` of `SDIFileEntry`, `mData` 0.
      - The string table sits at C, the end of the entries rounded up to 32, copied byte for byte.
      - D is C plus `string_table_length`, rounded up to 32.
      - Gaps are zero. `node_offset`, `file_entry_offset` and `string_table_offset` become A, B and C. The other fields are kept.
    - **At 0x20 + D:** the console's file data, `file_data_length` bytes long, with each rule's file converted in place. Zero bytes follow, to the next multiple of 32, so a read the game rounds up to 32 stays inside the file. The file ends there.

    Every offset a node or entry holds (names, `mDataOffset`, `mFirstIdx`) is kept, so names, data and order are the console's. So are `_14` and `_18`: `JKRCompArchive`'s main-RAM part then still follows its info block, and its ARAM part still follows that.
  - **Conversions** run on a file's `mSize` bytes, in place:
    - `fg_data`: each whole 0x206-byte element goes through `ac_FgData_from_console`, and its host bytes are written back. A remainder is kept.
    - `u32_table`: each whole 4-byte word is swapped. A remainder is kept.
    - `palettes`: each whole 2-byte entry is swapped. An odd size is malformed.
    - `face` follows `mPlib_Get_UseFaceTexRom_p_common` and `mPlib_Get_UseFacePalletRom_p` (`m_player_lib.c:981-1010`):
      - The file is records of 0xE20 bytes, each 0xE00 bytes of texels followed by a 0x20-byte palette. The last record's palette is followed by the sunburn palettes, to the file's end.
      - Record k's texels are bytes k × 0xE20 to k × 0xE20 + 0xE00, for each k whose range ends at or before the file's end. They are kept.
      - Every other byte belongs to a palette, and each run of them is swapped as 2-byte entries. A run of odd length is malformed, and so is a file shorter than 0xE00.
  - **`ac-import`:**
    - begins an import with `importer_id` and `importer_version`;
    - adds the entries through `add_entries`, and finishes;
    - on success, prints `sl_import_stats` as one line, `entries <n> converted <n> reused <n> size <bytes>`, and exits 0;
    - on a failure, prints the failing entry's path from `add_entries`, or `begin` or `finish` for those steps, and `sl_result_string`, aborts, and exits 1;
    - on wrong arguments, prints its usage and exits 2.
  - **The port's CMake:**
    - `SONAR_BUILD_TOOLS` is set on before sonarlib's `add_subdirectory`.
    - A new INTERFACE library, `ac_headers`, holds `ac_game`'s include directories, `SONAR_PORT=1` and the adapter's forced includes, and `ac_game` links it in place of its own.
    - A static library, `ac_import_lib`, holds `archive.cpp`, `import.cpp` and the converters, through `sonar_add_schema(ac_import_lib importer/ac.schema PREFIX ac LANGUAGE CXX INCLUDES JSystem/JKernel/JKRArchive.h m_field_make.h)`. It links `ac_headers`, `sonar::import` and `sonar::base`.
    - `ac_import_lib` defines `F3DEX_GBI_2` and `_LANGUAGE_C` itself, publicly, as the port's tests and `famicom_core.cpp` do. `m_field_make.h` needs them, and the game's units take them from configure.py's flags (`cflags_common`), which `ac_headers` does not carry.
    - `ac-import` and both tests link `ac_import_lib`.
- **Leaves out:**
  - **Audio:** `audiorom.img`, whose bank tables jaudio turns into pointers in place (`Nas_BankOfsToAddr_Inner`, `system.c:814`), and the boot jingle's sequence, bank and wave set, linked into the executable. Step 6f runs the game silent. Audio's import is specified with kits/jaudio's glue.
  - **The system font** `JUTResFONT_Ascfont_fix12`, linked into the executable rather than read from the disc (step 6f).
  - **Every other file in the archives**, kept as the console's bytes and listed in the port's notes as not yet converted:
    - in `forest_1st.arc`: the mail, `ps`, `psz`, `select`, `super` and `superz` tables;
    - in `forest_2nd.arc`: `fgnpcdata.bin`, `my_original.bin`, `needlework.bin`, the room floor and wall, the stock and island schedules, and the `.bti` images;
    - all of `famicom.arc`'s contents.
  - **Other inputs:** compressed archives, and compressed files under a rule; `foresta.rel.szs`, `/static.map` and the stream files.
  - **Build steps:** verifying, importing and mounting in the build (step 6f).
- **Proof:**
  - **`tools_schema_nested`** (sonarlib):
    - `schema_nested.schema` describes `Outer::Inner`, a nested structure with a member function, and is added with `LANGUAGE CXX`.
    - Console bytes worked out by hand convert field by field, and back to the same bytes.
  - **`ac_import_archive`** (port, no disc). The test builds a console archive byte by byte, worked out by hand. It holds:
    - a root node and a `DATA` node, with their `.` and `..` entries and a directory entry;
    - `fgdata.bin`: two elements and a 3-byte remainder;
    - `string_data_table.bin`: five words and 2 extra bytes;
    - `pallet_boy.bin`: two palettes;
    - `face_boy.bin`: two records and three sunburn palettes;
    - a file no rule names;
    - `_14` and `_18` nonzero.

    Converted, it gives:
    - the header and info block in the layout above;
    - each node and entry field equal to the console's big-endian value, with `mData` 0, and `JKRArchive::SDIFileEntry`'s `getNameOffset`, `getFlags` and `isDirectory` returning the console's values;
    - the string table, every texel and every unconverted byte of the data equal to the console's;
    - each converted value equal to the console's, read big-endian;
    - with no rules, the directory alone converted.

    Each refusal above returns its result.
  - **`ac_import_disc`** (port). It runs when the CMake cache variable `AC_DISC` names a disc image or an extracted directory, and is skipped (77) otherwise.
    - The disc's ID and revision are `AC_VERSION`'s.
    - `ac-import` run twice, the second time into a new output with the same cache, gives the same package bytes, with `converted` 0. A third run with a new cache gives them again.
    - The package mounts through `fs` with `SL_MOUNT_PACKAGE`, importer `ac`, version 1, and each entry reads whole.
    - Each archive entry, checked against the disc's file rather than the importer's code, passes `import_checks.hpp`'s checks for every node, entry, string and data byte.
    - The `copy` entries equal the disc's bytes.
    - The test reads the disc's files itself: from an image through formats/disc; from an extracted directory as host files, `sys/boot.bin` for the ID and revision and `files/<name>` for each file.
  - **Gates:**
    - the port: its build and `ctest`;
    - sonarlib: dev `check-tests`, ci-clang without warnings, clang-format clean;
    - the port's new files: clang-format clean, with the decompilation's `.clang-format`.
- **Docs:**
  - porting-model.md (Import): archives kept whole, with their directories laid out again for the host; what stays in the console's byte order and what is swapped; `sonar_add_schema`'s `LANGUAGE`.
  - `port/README.md`, the port's notes: the package's entries, and each archive's converted files and the ones not yet converted.

#### Step 6d: `kits/vi` and `kits/pad`

- **Does:** two kits, for any GameCube port ([decisions.md](decisions.md) D44).
  - `kits/vi` puts the Dolphin SDK's video library on the runtime's retrace clock: retrace waits, the retrace count, and the pre- and post-retrace callbacks at each virtual retrace.
  - `kits/pad` puts the pad library on `input`: reads in the SDK's `PADStatus` layout, sampled at their partition's deadline, and the motor through rumble.
  - A port's glue defines the SDK's functions on them, as it does on `kits/dolphin_os` and `kits/card`. Animal Crossing's glue is step 6f's. This step changes sonarlib only.
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **VI's functions:**
    - The kit takes `VIWaitForRetrace`, `VIGetRetraceCount`, the two callback setters, `VISetNextFrameBuffer`, `VISetBlack`, `VIFlush`, the frame buffer getters, `VIGetTvFormat` and `VIGetDTVStatus`.
    - The retrace interrupt is the SDK's (`vi.c:165-216`): the count goes up, the pre-retrace callback runs, flushed settings take effect, then the post-retrace callback runs and waiting threads wake. The runtime's retrace callback does this, in interrupt context when os runs.
    - The frame buffer and black calls are latched as the console latched them, and they present nothing, since frames go through `render`. The kit reports them, so a port's presenter can follow them.
    - The glue (step 6f) defines `VIInit` on `sl_vi_init`, and `VIConfigure` and `VIConfigurePan` with no work.
  - **PAD's functions:**
    - The kit takes `PADInit`, `PADRead`, `PADControlMotor`, `PADControlAllMotors` and `PADSetSpec`.
    - `PADReset` and `PADRecalibrate` have nothing to do: a virtual controller needs no probe, and `input`'s bindings own its calibration. The glue defines them to return true with no work.
    - The analog mode: every read gives what mode 3 gives, 8-bit sticks and triggers, with analog A and B 0, since the GameCube profile has no analog A or B. Animal Crossing sets mode 3 (`JUTGamePad.cpp:72`). A port whose game depends on another mode's reduced precision handles it in its glue.
    - `Padclamp.c` stays as the decompilation has it, and the port compiles it.
  - **Sampling** ([platform.md](platform.md), Input):
    - A read takes one of `input`'s two views. The default is the retrace view (`tick_view` 0), for games that read from a retrace callback or a retrace loop, such as Animal Crossing's `padmgr`. The tick view is for games that read once per frame.
    - A button pressed and released within one partition reads as held in that read, so a tap shorter than a retrace is never lost.
  - **Interrupt context:**
    - The game's VI callbacks run inside the runtime's retrace callback, so they may call only non-blocking functions, such as the kit's own setters and `kits/dolphin_os`'s message sends.
    - A thread that spins on the retrace count without blocking stops time in deterministic mode ([platform.md](platform.md), Console CPU model). Animal Crossing's three such loops (`boot.c:416`, `JUTConsole.cpp:397`, `JUTException.cpp:556`) are Portability edits the port makes once its path reaches them; step 6f's path does not.
- **Files** (sonarlib):
  - `kits/CMakeLists.txt`;
  - new `kits/vi/CMakeLists.txt`, `kits/vi/include/sonar/vi/vi.h`, `kits/vi/src/vi.cpp`, `kits/vi/tests/vi_test.cpp`, `kits/vi/tests/vi_c.c`;
  - new `kits/pad/CMakeLists.txt`, `kits/pad/include/sonar/pad/pad.h`, `kits/pad/src/pad.cpp`, `kits/pad/tests/pad_test.cpp`, `kits/pad/tests/pad_c.c`;
  - the docs below.

  The targets are `sonar::kit_vi` and `sonar::kit_pad`, laid out as `kits/card` is. Each links only `sonar::core`, and neither depends on the other (architecture.md, rule 4). Both are installed as `kits/dolphin_os` is: `cmake/SonarInstall.cmake` exports them and their include directories, and the package test (`tests/package/CMakeLists.txt`, `main.c`) links both and calls `sl_vi_retrace_count()` and `sl_pad_read(NULL)`. Their tests are `kit_vi` and `kit_pad`, unit tier.
- **Declarations** (C, `SL_EXTERN_C_BEGIN`):

  ```c
  /* vi.h */
  #define SL_VI_TV_NTSC 0 /* the SDK's VI_NTSC to VI_EURGB60 */
  #define SL_VI_TV_PAL 1
  #define SL_VI_TV_MPAL 2
  #define SL_VI_TV_DEBUG 3
  #define SL_VI_TV_DEBUG_PAL 4
  #define SL_VI_TV_EURGB60 5

  typedef void (*sl_vi_retrace_callback)(uint32_t count); /* VIRetraceCallback */

  typedef struct sl_vi_desc {
      uint32_t tv_format; /* SL_VI_TV_*: the disc's region, as the port knows it */
  } sl_vi_desc;

  /* VIInit. NULL desc: NTSC. SL_ERROR_NOT_INITIALIZED when the runtime is not running,
     SL_ERROR_ALREADY_INITIALIZED when started, SL_ERROR_INVALID_ARGUMENT for a format past 5, a runtime
     callback's error. Main thread. */
  SL_API sl_result sl_vi_init(const sl_vi_desc* desc);
  /* Removes the runtime callback and clears the kit's state. Before sl_runtime_stop. Main thread. */
  SL_API void sl_vi_shutdown(void);

  SL_API sl_result sl_vi_wait_for_retrace(void);                      /* VIWaitForRetrace */
  SL_API uint32_t sl_vi_retrace_count(void);                          /* VIGetRetraceCount */
  SL_API sl_vi_retrace_callback sl_vi_set_pre_retrace_callback(sl_vi_retrace_callback callback);
  SL_API sl_vi_retrace_callback sl_vi_set_post_retrace_callback(sl_vi_retrace_callback callback);
  SL_API void sl_vi_set_next_frame_buffer(void* frame_buffer);        /* VISetNextFrameBuffer */
  SL_API void sl_vi_set_black(int black);                             /* VISetBlack */
  SL_API void sl_vi_flush(void);                                      /* VIFlush */
  SL_API void* sl_vi_next_frame_buffer(void);                         /* VIGetNextFrameBuffer */
  SL_API void* sl_vi_current_frame_buffer(void);                      /* VIGetCurrentFrameBuffer */
  SL_API int sl_vi_black(void);                                       /* the black in effect */
  SL_API uint32_t sl_vi_tv_format(void);                              /* VIGetTvFormat */
  SL_API uint32_t sl_vi_dtv_status(void);                             /* VIGetDTVStatus */

  /* pad.h */
  #define SL_PAD_MAX_CHANNELS 4
  #define SL_PAD_CHAN0_BIT 0x80000000u /* channel n: SL_PAD_CHAN0_BIT >> n */
  #define SL_PAD_ERR_NONE 0
  #define SL_PAD_ERR_NO_CONTROLLER (-1)
  #define SL_PAD_ERR_NOT_READY (-2)
  #define SL_PAD_ERR_TRANSFER (-3)
  #define SL_PAD_MOTOR_STOP 0
  #define SL_PAD_MOTOR_RUMBLE 1
  #define SL_PAD_MOTOR_STOP_HARD 2

  /* PADStatus, field for field: 12 bytes, err at 0x0A. */
  typedef struct sl_pad_status {
      uint16_t button; /* PAD_BUTTON_* (sonar/input.h's SL_GC_BUTTON_*) */
      int8_t stick_x;
      int8_t stick_y;
      int8_t substick_x;
      int8_t substick_y;
      uint8_t trigger_l;
      uint8_t trigger_r;
      uint8_t analog_a;
      uint8_t analog_b;
      int8_t err; /* SL_PAD_ERR_* */
  } sl_pad_status;

  typedef struct sl_pad_desc {
      int32_t tick_view; /* nonzero: SL_INPUT_VIEW_TICK; 0: SL_INPUT_VIEW_RETRACE */
  } sl_pad_desc;

  /* PADInit: enables the four channels. NULL desc means every default; a second call replaces the desc. Any
     thread. */
  SL_API sl_result sl_pad_init(const sl_pad_desc* desc);
  /* Disables the channels. Any thread. */
  SL_API void sl_pad_shutdown(void);
  /* PADRead: fills status[0..3] and returns the channels read without error, each SL_PAD_CHAN0_BIT >> n. Where
     input.h's views may be read. */
  SL_API uint32_t sl_pad_read(sl_pad_status status[SL_PAD_MAX_CHANNELS]);
  /* PADControlMotor. SL_ERROR_INVALID_ARGUMENT for a channel past 3 or a command past 2,
     SL_ERROR_NOT_INITIALIZED before sl_pad_init. Any thread. */
  SL_API sl_result sl_pad_control_motor(int32_t channel, uint32_t command);
  /* PADControlAllMotors: commands[0..3], each as above. */
  SL_API sl_result sl_pad_control_all_motors(const uint32_t commands[SL_PAD_MAX_CHANNELS]);
  /* PADSetSpec; 5, the SDK's, until set. Any thread. */
  SL_API void sl_pad_set_spec(uint32_t spec);
  ```

  `pad.h` includes `sonar/input.h`. Each header asserts its layouts statically: `sl_pad_status` is 12 bytes, with each field at `PADStatus`'s offset. The glue checks the SDK's structure and constants against them, as `dolphin_os.c` does.
- **Behavior:**
  - **`kits/vi`:**
    - `sl_vi_init` registers one runtime retrace callback. For retrace index i, it runs the following with count = (uint32_t)(i + 1), which equals `sl_vi_retrace_count()` there:
      1. the pre-retrace callback, if set, with count;
      2. a pending flush takes effect: the frame buffer and black as they were at the flush become the current ones;
      3. the post-retrace callback, if set, with count.
    - `sl_vi_wait_for_retrace` is `sl_retrace_wait(NULL)`, with its errors, including `SL_ERROR_UNSUPPORTED` from a callback or interrupt context. With os, a game thread other than the tick thread returns after the retrace's callbacks have run.
    - `sl_vi_retrace_count` is the low 32 bits of `sl_retrace_count`. It is 1 or more once the kit can start, since `sl_runtime_start` fires retrace 0 (`runtime.cpp:58`). Unlike `VIInit` (`vi.c:395`), init does not reset it: there is one retrace clock.
    - The setters return the previous callback. NULL means none.
    - `sl_vi_set_next_frame_buffer` and `sl_vi_set_black` take effect at the first retrace after the next `sl_vi_flush`. The flush snapshots them, as `VIFlush` copies its registers to the shadow set (`vi.c:841-857`): a set made after a flush, before its retrace, waits for the next flush. `sl_vi_next_frame_buffer` returns the last frame buffer set, at once.
    - After `sl_vi_init`, black is in effect (1) and both frame buffers are NULL, as `VIInit` leaves them (`vi.c:451`).
    - `sl_vi_tv_format` is the desc's format, with DEBUG read as NTSC and DEBUG_PAL as PAL, as `VIGetTvFormat` folds them (`vi.c:944-966`).
    - `sl_vi_dtv_status` is 1 while `sl_os_settings`' `component_cable` is on, and 0 otherwise.
    - Every function but init and shutdown is lock-free and safe on any thread and in the callbacks.
  - **`kits/pad`:**
    - **`sl_pad_read`**, for each channel n:
      - Before `sl_pad_init`, after `sl_pad_shutdown`, when `sl_input_gc_read(n, view, …)` fails, or when the pad is not connected: every field 0, err `SL_PAD_ERR_NO_CONTROLLER`.
      - Otherwise:
        - button is the held buttons, plus those pressed in the partition and no longer held;
        - the sticks and triggers are the profile's;
        - analog A and B are 0;
        - err is `SL_PAD_ERR_NONE`, and the channel's bit is in the result.
    - **The motor:**
      - `sl_pad_control_motor` sends the command to `sl_input_rumble(channel, …)`. STOP, RUMBLE and STOP_HARD map to `SL_INPUT_RUMBLE_STOP`, `_START` and `_HARD_STOP`.
      - STOP_HARD becomes STOP while the spec is below 2 (`Pad.c:461`).
      - `sl_pad_control_motor` checks its arguments first: a channel below 0 or past 3, or a command past 2, gives `SL_ERROR_INVALID_ARGUMENT`. Then `SL_ERROR_NOT_INITIALIZED` before `sl_pad_init`. Otherwise it returns `sl_input_rumble`'s result.
      - `sl_pad_control_all_motors` gives `SL_ERROR_INVALID_ARGUMENT` for NULL commands. It checks all four commands before sending any, then sends all four and returns the first error, or `SL_OK`.
      - `sl_pad_init` always returns `SL_OK`. `sl_pad_read(NULL)` reads nothing and returns 0.
    - The kit keeps its state in atomics. `sl_pad_read` is a game-side call of `input`'s, and the motor calls are safe on any thread.
- **Leaves out:**
  - VI: `VIGetNextField`, `VIGetCurrentLine`, `VISetTrapFilter`, `VISetGamma` and `VIEnableDimming`, which Melee, Twilight Princess and Phantasy Star Online call, until a port needs them. Also anything a render mode configures.
  - PAD: `PADSetSamplingRate`, `PADSetSamplingCallback`, `PADSync`, `PADGetType` and `PADGetSpec`, and analog modes other than 3.
  - Animal Crossing's glue and its Portability edits (step 6f).
- **Proof:**
  - **`kit_vi`** (unit), in deterministic mode:
    - Init:
      - `sl_vi_init` before the runtime runs gives `SL_ERROR_NOT_INITIALIZED`, and twice gives `SL_ERROR_ALREADY_INITIALIZED`.
      - After `sl_vi_shutdown` no callback runs, and init works again.
    - Without os, each of n calls of `sl_vi_wait_for_retrace` raises `sl_vi_retrace_count()` by one from its value at init (1), and it equals the runtime's count after each call.
    - The callbacks:
      - pre and then post run once per retrace, with the runtime's index + 1, and `sl_vi_retrace_count()` gives the same inside them;
      - each setter returns the previous callback, and NULL stops it.
    - Latching:
      - a next frame buffer and black, set without a flush, change nothing at the next retrace;
      - after a flush, the pre-retrace callback still sees the old ones, and the post-retrace callback sees the new;
      - `sl_vi_next_frame_buffer` gives the new one at once;
      - a set made after a flush, before its retrace, is not taken at that retrace.
    - The state after init is black 1 with NULL frame buffers.
    - With os: the callbacks run in interrupt context (`sl_os_irq_active`). A game thread other than the tick thread, waiting in `sl_vi_wait_for_retrace`, returns after both callbacks of its retrace ran. The wait from a callback gives `SL_ERROR_UNSUPPORTED`.
    - `sl_vi_tv_format` is the desc's, with DEBUG giving NTSC and DEBUG_PAL giving PAL. `sl_vi_dtv_status` follows `component_cable` through `sl_os_settings_set`.
    - `vi_c.c` compiles `vi.h` as C.
  - **`kit_pad`** (unit). `input` is started with a backend that records rumble. A gamepad is added and its events are reported through `sl_input_device_add` and `sl_input_device_event`, and partitions are begun with `sl_input_begin_retrace` and `sl_input_begin_tick`.
    - Before `sl_pad_init`, every channel reads `SL_PAD_ERR_NO_CONTROLLER` with zero fields, and the result is 0.
    - One pad on port 0:
      - its buttons, sticks and triggers read as the profile maps them, with analog A and B 0 and err 0, and the result is `SL_PAD_CHAN0_BIT`;
      - channels 1 to 3 read `SL_PAD_ERR_NO_CONTROLLER` with zero fields.
    - The deadline: an event stamped at a retrace's deadline is in that retrace's read, and one stamped after it is in the next.
    - A press and release inside one partition reads as held in that read and released in the next.
    - With `tick_view` set, reads follow the tick partition, not later retraces.
    - Removing the device reads `SL_PAD_ERR_NO_CONTROLLER`, and adding it again restores channel 0.
    - The motor:
      - RUMBLE reaches the backend at `sl_input_update` with intensity 1;
      - STOP reaches it with intensity 0;
      - STOP_HARD reaches it with `hard_stop` 1, and after `sl_pad_set_spec(1)` with 0;
      - `sl_pad_control_all_motors` reaches each port;
      - a bad channel (negative or past 3), a bad command or NULL commands give `SL_ERROR_INVALID_ARGUMENT` and send nothing, before init too;
      - with input stopped, `sl_pad_control_motor` returns input's error.
    - `pad_c.c` compiles `pad.h` as C, with the layout assertions.
  - **Gates:** dev `check-tests`, ci-clang without warnings, clang-format clean.
- **Docs:**
  - platform.md (Input): how `kits/pad` reads a profile; its views and the tap rule.
  - architecture.md: the two kits in the module table.
  - time-and-interpolation.md: `kits/vi`'s retrace interrupt, where it describes `VIWaitForRetrace`.

#### Step 6e: time while every game thread waits

- **Does:** in deterministic mode, time no longer stops when the tick thread blocks in `os`. When the tick thread waits on a queue, a mutex, a condition, a sleep or a join, and no other game thread can run, the runtime moves time to the next retrace as the tick thread's own wait would: due alarms fire, the retrace's interrupt runs, a tick begins when the retrace is past the current tick's last, and woken threads run. It repeats until a game thread can run. The console did the same: the CPU idled and the video interrupt kept coming. This step changes sonarlib only.
- **Why:** Animal Crossing's boot sleeps 2.5 seconds on its main thread (`msleep(2500)`, `boot.c:262`), which is the tick thread until the graph thread's first `sl_tick_wait`, and a loader that waits for a read or an alarm on the tick thread does the same. Today that wait never ends in deterministic mode. Only the thread driving ticks moves virtual time, and it is the one blocked.
- **Settled here:**
  - **Who moves time:** a host thread of the runtime's, the idle driver, started by `sl_runtime_start` when os runs in deterministic mode and joined by `sl_runtime_stop`. It never becomes the tick thread: `sl_tick_wait` from the tick thread afterwards begins the tick after the ones the driver began, and never fails with `SL_ERROR_BUSY` because of the driver.
  - **When:** each step needs all of the following, checked with the CPU held (`sl_os_hold_begin`), so nothing changes while it moves time:
    - the runtime is running, not paused, and no thread is driving ticks (inside `sl_tick_wait`, or in the tick thread's `sl_retrace_wait`);
    - the tick thread is a game thread, created or attached, in `SL_OS_THREAD_WAITING`, or suspended;
    - no game thread is ready, running, in interrupt context or in a blocking host call (`SL_OS_THREAD_HOST`). A thread in a host call may be about to send the message the others wait for, and when it returns depends on the host, so time waits for it.

    A tick thread outside os, such as a test's host thread, is never covered: it may be running, and only it knows. Neither is normal mode (see Leaves out).
  - **What one step does:** exactly what the tick thread's `sl_retrace_wait` does when it drives: time jumps to the next retrace's deadline; if that retrace is past the current tick's last, the next tick begins, running the tick boundary's work (dumps, render, settings, `sl_fs_dispatch`) on the driver's thread; the retrace fires; then the fixed point delivers the alarms due and the retrace's interrupt, before the hold ends. The game threads the step woke then run, and the driver waits for the CPU to go idle again before it checks for the next step.
  - **A sleeping tick thread** (`sl_os_thread_sleep`, an alarm it waits for) wakes at the first retrace fixed point at or after its time, as any thread does in deterministic mode.
  - **Spin loops:** a yield (`sl_os_thread_yield`) lets equal and higher priority threads run but never moves time, so a spin loop waiting for another thread or for interrupt context must block. The Portability edit for one calls `sl_os_thread_sleep(1)`, which waits for the next fixed point in deterministic mode and one console tick in normal mode. This replaces platform.md's yield.
  - **A deadlock the game made**, every game thread waiting on another, no longer hangs: time runs on, retrace by retrace, with nothing woken, as the console's would.
- **Files** (sonarlib):
  - `src/core/os/cpu.hpp`, `src/core/os/cpu.cpp`, and `thread.cpp` where a thread's host thread is recorded: os's internal quiescence check and wait, below;
  - `src/core/runtime/runtime.hpp`, `src/core/runtime/runtime.cpp`: `Runtime::idle_retrace`, below;
  - `src/core/runtime/runtime_api.cpp`: the idle driver;
  - `include/sonar/runtime.h` and `include/sonar/os.h`: their header comments;
  - `tests/unit/core/runtime_os_test.cpp`;
  - the docs below.
- **Internal interfaces** (C++, not public):
  - `os::Thread` records its host thread's `std::thread::id` when the host thread first runs game code or attaches.
  - **os keeps the tick thread's id.** `void os::set_tick_thread(std::thread::id)` stores it under os's lock and notifies `Cpu::idle_cv`. The runtime calls it wherever it assigns `tick_thread_` (`sl_runtime_start`, `wait_tick`, `wait_event`), under its own mutex, which keeps the lock order (the runtime's mutex, then os's lock), and with a default id when it stops. So a driver blocked in os always checks the current tick thread: the graph thread's first `sl_tick_wait` takes the ticks from the boot thread while the driver waits.
  - `bool os::wait_quiescent(const std::atomic<bool>& stop)` blocks until stop is set, os is stopping, or the CPU is idle and the conditions above hold for the tick thread os keeps; it returns true in the last case. It waits on `Cpu::idle_cv`, which every state change it reads already notifies or is made to notify, `sl_os_stop`'s `stopping` included, so it never polls.
  - `bool os::quiescent()` checks the same conditions with the CPU held, under os's lock.
  - `sl_result Runtime::idle_retrace()` does one step's runtime part as above, with the virtual clock:
    - `SL_OK` when it moved time;
    - `SL_ERROR_BUSY` when a thread drives ticks, or when `os::quiescent` no longer holds inside the hold, changing nothing;
    - `SL_ERROR_NOT_INITIALIZED` when stopped;
    - `SL_ERROR_UNSUPPORTED` with a host clock or while paused.

    It runs the hooks as a driving `wait_retrace` does, `hold_begin` first, and checks `os::quiescent` from inside that hold through a hook. It leaves `tick_thread_` alone.
  - **The step and the runtime's waits.** `idle_retrace` sets a private flag, `idle_step_`, under the runtime's mutex before `hold_begin`, and sets `driving_` only once the hold is taken and the check has passed, so a game thread that waits with its token cannot keep `hold_begin` from returning. `wait_tick`, `wait_event` and `wait_retrace` wait while `idle_step_` is set before they decide whether to drive, with their token released as their other waits release it (`block_begin`, `block_end`). Clearing `idle_step_` and `driving_` notifies the runtime's condition. So `sl_tick_wait` never fails with `SL_ERROR_BUSY` because of the driver, and the tick thread's `sl_retrace_wait` right after a step drives as it would have.
  - **Waiting out a pause or a driver.** `bool Runtime::wait_steppable(const std::atomic<bool>& stop)` blocks on the runtime's condition until the runtime is not paused and no thread drives (true), or stop is set or the runtime stops (false). `resume` already notifies it. After `SL_ERROR_BUSY` or `SL_ERROR_UNSUPPORTED` the driver calls it before `wait_quiescent` again, so neither a paused runtime nor a suspended tick thread inside `sl_tick_wait` makes the driver spin.
  - `std::thread::id Runtime::tick_thread_id() const`.
  - **The driver** is an `os::HostThread` named `sl-idle-driver`, not a `std::thread`.
  - **Stopping.** `sl_runtime_stop` sets the driver's stop flag, notifies `Cpu::idle_cv` and the runtime's condition, and joins the driver before stopping the runtime, so no step runs during or after the stop. Called from a game thread that holds the token, it releases the token around the join, as `Runtime::wait_idle` does, so a driver inside `hold_begin` can finish.
- **Behavior kept:**
  - Normal mode is unchanged.
  - Deterministic runs that never block the tick thread in os give the same order as before: `runtime_os`'s existing scene keeps its log.
  - A tick thread that waits in `sl_tick_wait` or `sl_retrace_wait` drives time itself, as before; the driver steps only while it waits elsewhere.
- **Leaves out:**
  - **Normal mode.** While the tick thread waits outside the runtime, retraces still wait for its next tick or retrace wait and then fire together, so other threads' retrace waits stall meanwhile. Covering it needs a driver that sleeps to each retrace's wall deadline and yields to the tick thread as soon as it wakes; it is specified when a port's normal-mode run needs it.
  - Speeding through long sleeps: one step per retrace, so a sleep of an hour is about 216,000 steps.
- **Proof:** new cases in **`runtime_os`** (unit), each with os and the runtime deterministic, at 20 Hz ticks over NTSC retraces (3 per tick) as the existing scene runs:
  - **The sleeping tick thread.** An attached main thread starts the runtime, then sleeps for 10 retraces' worth of console ticks (`sl_os_ns_to_ticks(sl_rate_time_ns(ntsc, 10))`). A retrace callback logs each retrace with its virtual time; a pad thread at a higher priority logs each `sl_retrace_wait` return; the tick hook's effect is seen through `sl_tick_count`. Expected, worked out by hand from the rules above: retraces 1 to 10 fire in order, each at its own time; ticks 1, 2 and 3 begin at retraces 3, 6 and 9; the pad thread logs counts 2 to 11 in order; the sleep returns at retrace 10's fixed point, with `sl_os_ticks` at that retrace's time. The main thread's next `sl_tick_wait` returns tick 4, at retrace 12. The whole log is the same across 10 runs.
  - **An alarm through a queue.** The tick thread waits on a queue that an alarm, due 4 retraces later, fills from interrupt context: the wait returns at retrace 4's fixed point.
  - **A host call holds time.** While the tick thread waits on a queue, a lower-priority game thread gives up the token (`sl_os_token_release`) and sleeps 50 ms of real time in the host. `sl_retrace_count` is unchanged when it acquires the token again. Its then sending to the queue wakes the tick thread before any retrace fires.
  - **A tick thread outside os.** The test's host thread starts the runtime without attaching and a game thread sleeps: no retrace fires within 50 ms of real time, as today. The host thread's `sl_tick_wait` then drives as before.
  - **Stop.** A created game thread becomes the tick thread through one `sl_tick_wait`, then sleeps a whole minute of console time. `sl_runtime_stop`, from the test's host thread, returns with the driver joined: `sl_retrace_count` and `sl_tick_count` then stay unchanged across 50 ms of real time. `sl_os_stop` then abandons the sleeping thread, as it abandons any blocked thread.
  - **A deadlock.** Two game threads, one the tick thread, each wait on a queue only the other fills. The test's host thread sees `sl_retrace_count` pass 1000, within 10 seconds of real time, and `sl_runtime_stop` still returns.
  - **Gates:** dev `check-tests`, ci-clang without warnings, clang-format clean; asan-gpu is not needed, as no GPU code changes. The existing `runtime_os`, `os_*`, `kit_vi` and `kit_dolphin_os` tests pass unchanged.
- **Docs:**
  - platform.md (Console CPU model): the Spin loops rule's sleep in place of a yield; in Deterministic mode, that time keeps moving while every game thread waits, retrace by retrace.
  - time-and-interpolation.md (The retrace clock): the deterministic-mode bullet, that retraces and ticks go on, one retrace at a time, while the tick thread waits in os and no game thread can run.
  - `include/sonar/runtime.h`'s comment ("The tick thread" and "Deterministic mode").

#### Step 6f: the port's program, to play's first frame

- **Does:** Animal Crossing builds as one executable, `ac_port`, and runs on sonarlib headless, in deterministic mode, from boot to play's first frame, reading the disc's data from step 6c's package. emu64's entry points do nothing yet (step 6g), and the SDK's GX units write into a sink that counts and discards (step 6h hands it to the GX front end). The game runs silent. This step changes the port, sonarlib's docs, and base's system allocator, which must not reach a game's `operator new`.
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens). Linking the game today leaves 144 symbols undefined: DVD, VI and PAD's, 97 of GX's, and `cKF_Animation_R_getDataTable`, `getFixedTable`, `getFlagTable` and `getKeyTable`, `guScaleF`, `guTranslateF`, `_f_rodata`, `_e_data` and `sl_card_graphics_layout`, with `__dso_handle` and `_GLOBAL_OFFSET_TABLE_` from the partial link. Each is settled below.
  - **What is linked:**
    - the SDK's GX units, except `GXFifo.c` (see The GX units);
    - not emu64's `emu64.c`: the glue defines what the game calls from it (see emu64's entry points). `emu64_utility.c` and `emu64_print.cpp` stay;
    - `sonar::kit_vi`, `sonar::kit_pad` and `sonar::fmt_card`, the last for `sl_card_graphics_layout`, which `dolphin_card.c` calls;
    - out-of-line copies of the C99 inlines the game calls without a definition. `guScaleF` and `guTranslateF` (`gu.h:24`, `:31`) are in a glue file, `game_inlines.c`, that includes their header and declares each `extern inline`, as `msl_inlines.c` does for MSL's math. `cKF_Animation_R_getFlagTable`, `getFixedTable`, `getKeyTable` and `getDataTable` are defined in `c_keyframe.c` itself (`:558-608`), not in a header, so a guarded Portability edit after them declares each `extern inline` there, which makes that unit emit them.
  - **Portability edits on the path** (porting-model.md's form, `#ifdef SONAR_PORT /* sonarlib port: <reason> */ … #else <original> #endif`; an edit that compiles the same in both builds needs no guard):
    - `JKRExpHeap.cpp`: each `0x10` that is the size of a block's header (`CMemBlock`), not an alignment, becomes `sizeof(CMemBlock)`. The builder lists each site and why it is the header, such as `:93`'s `p2 - 0x10`.
    - `jsyswrap.cpp:476`: `SystemHeapSize`'s `0xD0` becomes an expression of host sizes that equals 0xD0 at the console's sizes. The builder shows the derivation, from what the system heap's creation takes from the arena before its first block.
    - `JKRHeap.cpp:301-327`, `operator new` and `delete`: as [porting-model.md](porting-model.md) (Statically linked modules) says, an allocation from a thread that is not a game thread (`sl_os_thread_current()` is NULL), or before `JKRHeap::sCurrentHeap` exists, goes to the host allocator (`malloc`, aligned as asked), and `delete` frees through JKR when the address lies in main memory (`sl_dolphin_os_memory_base` and its size) and through the host otherwise. The host compiler's sized (`std::size_t`) and aligned (`std::align_val_t`) forms of each are defined the same way, so no form bypasses the rule.
    - The rule calls `sl_os_thread_current`, which takes core os's lock, so sonarlib must never reach the game's `operator new` while it holds that lock. Its base allocator did: `system_alloc` (`src/base/alloc.cpp:10-11`) called the replaceable `::operator new`, so growing a handle pool under the lock (`HandlePool::add_page`, `src/core/os/thread.cpp:124`, from `sl_os_thread_attach`) re-entered the lock through the game's `operator new` and hung. Any port that wraps its game's `operator new` would hit this, so the fix is sonarlib's: base's system allocator takes memory from the C allocator, never the replaceable global `operator new`. That means `posix_memalign` and `free` on POSIX hosts and `_aligned_malloc` and `_aligned_free` on Windows, with alignment raised to at least `alignof(std::max_align_t)` and to a multiple of `sizeof(void*)`; a NULL result is NULL, as before. What sonarlib allocates through `sl_mem_alloc` never meets the game's rule. What the host's C++ library allocates for sonarlib (`std::thread`'s state, in `fs` and audio, made on the main thread at start-up) does, outside any of core's locks.
    - Static display lists the game writes into at run time lose `const`, since the host maps const data read-only: `ac_animal_logo.c:434`, `:466`, `:493`, `:610` and `m_player_tools.c_inc:15`.
    - jaudio's spin loops become `sl_os_thread_sleep(1)` in the loop's body ([platform.md](platform.md), Spin loops; step 6e): `dvdthread.c:259`, `:285`, `:332`, `:349`, and `os.c:45` (`Z_osRecvMesg`'s blocking wait).
    - `JFWDisplay.cpp:323-333`, `waitForTick`, is not edited. Its retrace branch waits on `JUTVideo`'s retrace queue, which `JUTVideo`'s post-retrace callback fills through the VI glue's `VISetPostRetraceCallback` (`sl_vi_set_post_retrace_callback`), so a frame lasts the retraces `setFrameRate` asks, as on the console. `sl_tick_wait` there does not work: the frame loop runs on the `initial_menu` thread (`initial_menu.c:390`) while the main thread, the tick thread, waits in `VIWaitForRetrace` (`sound_initial2`, `boot.c:271`), so `sl_tick_wait` returns `SL_ERROR_BUSY` at once (`runtime.cpp:261-262`), the loop never blocks, and the main thread's retrace wait never sees every other game thread blocked. Its time branch (`mTickRate` nonzero) is unchanged and unused, since `setFrameRate` sets `mTickRate` 0 and nothing else sets it.
    - `JFWDisplay.h:162`, `setFrameRate`, also calls `sl_clock_set_retraces_per_tick(framerate == 0 ? 1 : framerate)`, so `SetGameFrame` (`game.c:115`) sets the tick's length, as the console's frame wait counted retraces.
    - The renames in `names.h`, forced into every game unit: libc64's `malloc`, `free` and `sprintf` (`src/static/libc64/`) become `ac_malloc`, `ac_free` and `ac_sprintf`, as its other names are, so the host's C library keeps its own.
  - **The DVD glue** (`dolphin_dvd.c`), on the package `ac_port` mounts as `game:`:
    - `DVDInit` lists `game:` with `sl_fs_list`, recursively, into a table of every file and directory, sorted by path in byte order. An entry number is the index in that table.
    - A path the game names is relative to the disc's root: one leading `/` is dropped, and the rest is looked up without regard to ASCII case, as `SL_MOUNT_CASE_INSENSITIVE` does.
    - `DVDConvertPathToEntrynum` gives the entry number, or -1. `DVDFastOpen` fills the `DVDFileInfo`: `startAddr` holds the entry number, `length` the file's size, the command block's state 0. It is FALSE for a directory or a number out of range. `DVDOpen` is both. `DVDClose` is TRUE.
    - `DVDReadPrio` reads with `sl_fs_read` and returns the bytes read, or -1 on a failure. `DVDReadAsyncPrio` reads the same way, then calls its callback with that result before it returns TRUE; the callers on the path wait for the callback through a queue (`JKRDvdFile.cpp:94`) or poll the status (`JUTDirectFile.cpp:18`). `DVDGetCommandBlockStatus` is 0.
    - `DVDGetCurrentDiskID` returns `GAFE`, `01`, disc 0 and `AC_VERSION`'s revision. `DVDCheckDisk` is 1 and `DVDGetDriveStatus` 0.
    - `DVDOpenDir` and `DVDReadDir` are FALSE and `DVDCloseDir` TRUE: `JKRFileFinder` then finds nothing, and no path to play's first frame lists the disc. The stream functions fail (`DVDPrepareStreamAsync` FALSE, `DVDCancelStream` -1).
  - **The VI and PAD glue** (`dolphin_vi.c`, `dolphin_pad.c`) on step 6d's kits, as its spec settled: `VIInit` is `sl_vi_init(NULL)`, `VIConfigure` and `VIConfigurePan` do nothing, `PADReset` and `PADRecalibrate` return TRUE, `PADSetAnalogMode` does nothing. `Padclamp.c` is compiled again: the port's `replaced_sources` keeps `src/static/dolphin/pad/Padclamp.c`, as it keeps `OSTime.c`. No input module runs, so every channel reads no controller.
  - **The OS glue:** `OSInit` binds the calling thread, boot's main thread, as a game thread at the SDK's main priority, 16 (`sl_dolphin_os_thread_bind_current`), after it creates main memory. The OS calls on the path are otherwise bound already.
  - **The GX units** run on the host with their command bytes going to a sink the glue keeps (`port/adapter/include/port/gx_sink.h`, `dolphin_gx.c`):

    ```c
    void ac_gx_write_u8(u8 value);   /* each appends its value's bytes, big-endian, as the write gather pipe did */
    void ac_gx_write_u16(u16 value);
    void ac_gx_write_u32(u32 value);
    void ac_gx_write_f32(f32 value);
    u32 ac_gx_address(const void* pointer); /* below */
    void* ac_gx_pointer(u32 address);
    u64 ac_gx_bytes(void);                  /* bytes written outside display lists since start-up */
    ```

    - **Writes.** Under `SONAR_PORT`, `GX_WRITE_U8`, `U16`, `U32` and `F32` (`__gx.h`, and `GXPriv.h:28-29`) call these writers. `GXVert.h` declares its writers out of line, as its `TARGET_PC` branch does, and `GXVert.c` defines them on the writers. `GXWGFifo` is not defined, so any write left to it fails to compile. A game unit that writes `GXWGFifo` itself goes through the writers too; the builder lists any. `TARGET_PC` is not defined: the headers' other `TARGET_PC` branches stay as the console's.
    - **The sink.** Outside a display list, bytes are counted into `ac_gx_bytes` and discarded at each `GXFlush`. Between `GXBeginDisplayList` and `GXEndDisplayList` they go into the list's buffer, from its base to its end. A write past the end sets the list's overflow and is dropped, and `GXEndDisplayList` reads that overflow from the glue in place of `__piReg[5]`'s bit 26, so it returns 0 as the console's did.
    - **Addresses.** Where a unit writes a pointer as a 32-bit value (`GXCallDisplayList`'s list, the copy destinations at `GXFrameBuf.c:485` and `:546`, the texture images at `GXTexture.c:215` and `:322`, the TLUT at `:590`), it writes `ac_gx_address(pointer)`: the pointer's offset from main memory's base when it lies in main memory, as `OSCachedToPhysical` gives, and otherwise 0, counted as unmapped. `ac_gx_pointer` turns an offset back. Step 6h settles the addresses the front end reads.
    - **`GXFifo.c`** is not compiled. The glue defines what the game and the units call of it: `GXInitFifoBase`, `GXInitFifoPtrs`, `GXInitFifoLimits`, `GXSetCPUFifo`, `GXSetGPFifo`, `GXSaveCPUFifo`, `__GXSaveCPUFifoAux`, `GXGetCPUFifo`, `GXGetGPFifo`, `GXGetGPStatus`, `GXSetCurrentGXThread`, `GXGetCurrentGXThread` and `__GXFifoInit`, plus any other the builder finds. A FIFO object keeps its base, end, pointers and count in the SDK's `__GXFifoObj` fields. The CPU FIFO set to a display list's object makes it the sink's list; `__GXSaveCPUFifoAux` stores the bytes written as its count. `GXGetGPStatus` reports the GPU idle: not over or under its marks, read and command idle, no breakpoint.
    - **`GXInit.c`:** the four register pointers (`:88-91`) point at host arrays of the console's register blocks' sizes, zeroed. The write gather pipe's set-up (`IsWriteGatherBufferEmpty`, `EnableWriteGatherPipe` and its call at `:97`) and any interrupt handler's registration are guarded out.
    - **`GXMisc.c`:** `GXFlush` discards the sink's bytes. `GXSetDrawDone`, `GXWaitDrawDone` and `GXDrawDone` complete at once: `GXSetDrawDone` calls the draw-done callback directly, as the finish interrupt would have. `GXSetDrawSync` records its token and calls the token callback directly; `GXReadDrawSync` returns the last token. `GXAbortFrame` does nothing. The peeks and pokes of the frame buffer (`GXPeekARGB`, `GXPokeARGB`, `GXPeekZ`, `GXPokeZ`) read 0 and write nothing. The write gather pipe's reset (`GXResetWriteGatherPipe`, `PPCMfwpar` at `:62`) and the PE interrupt set-up (`__GXPEInit`'s handlers) are guarded out.
    - **Compiling on the host:**
      - an `unsigned long` that stands for the console's 32-bit word becomes `u32` where the host needs it: a definition whose header declares `u32` (`GXEndDisplayList`), or a value that holds a register. It compiles the same on the console, so it needs no guard;
      - a function a unit calls with no declaration in scope (`GXGetVtxDescv` and `GXGetVtxAttrFmtv` in `GXDraw.c:15-16`, and any other the builder finds) is declared in the decompilation's GX header of its kind, with the console's signature;
      - alignment assertions that cast a pointer to `u32` (`((u32)list & 0x1F)`), if they are compiled at all, cast through `uintptr_t`;
      - `__cntlzw` and `__sync` go into `intrinsics.h`: count leading zeros, 32 for 0, and a sequentially consistent fence;
      - `GXTransform.c`'s paired-single assembly (`WriteMTXPS4x3` and its kin) becomes C that writes the same floats in the same order through `ac_gx_write_f32`;
      - the verifier units (`GXVerify.c`, `GXVerifRAS.c`, `GXVerifXF.c`) are under `#if DEBUG` and compile to nothing, as on the console.
  - **emu64's entry points** (`port/adapter/emu64_glue.c`): `emu64_init`, `emu64_set_ucode_info`, `emu64_set_first_ucode`, `emu64_cleanup`, `emu64_refresh` and `emu64_texture_cache_data_entry_set` do nothing. `emu64_get_aflags` and `emu64_set_aflags` keep the flags in an array of emu64's size. `FrameCansel` is defined here, false (`jsyswrap.cpp` reads it). `emu64_taskstart` does nothing but the proof's check below.
  - **Audio:** the program starts no audio, so `AIInit` reports that the game will not be heard, and jaudio's threads run with no frames. `audiorom.img` is not in the package, so jaudio's load of it fails through its own error path (`dvdthread.c:166-174`) and calls `ImageLoaded`, which lets `neosproc` go on (`neosthread.c:56-70`). jaudio's boot sound is not read either. `BootSound` (`game64_dummy.c_inc:197-209`) registers `NIN_WAVE` and `NIN_BANK`, byte arrays linked into the program in the console's layout, which jaudio reads in place: `PTconvert` turns their 4-byte offsets into pointers, and `Wsys_`'s pointer fields (`bx.h:183-186`) lie at other offsets on the host, so `Wave_Test` (`waveread.c:61`) crashes. Under `SONAR_PORT` a Portability edit returns from `BootSound` after `Wavegroup_Init`, so that the registrations, the wave scene, the pass check and the ARAM callback pair are skipped; converting the boot sound as the font is converted belongs to audio's import. If jaudio cannot finish its boot this way, so that `Na_CheckNeosBoot` never returns TRUE and `sound_initial2` (`src/static/boot.c:270`) never ends, that is a gap, and the step stops with where jaudio waits.
    - **jaudio's heap at host sizes.** jaudio divides its audio heap in console bytes: `neosproc` takes `AGC.acmdBufSize` (0x70000, `neosthread.c:66-68`) from `audiomemory` (`game64.c_inc:587`, 0x90000) through `OSAlloc2`, and `__Nas_MemoryReconfig` gives the misc heap what is left of the session heap after the caches (`memory.c:1025-1070`). Its structures are larger on the host (`channel` 336 bytes against 0x100, `sub` 392 against 0xE0, `commonch` 40 against 0x20, `Acmd` 16 against 8, `WaveLoad` 24 against 0x10), so the misc heap runs out in `Nas_WaveDmaNew` (`system.c:194`). Two Portability edits grow the heap by `0x20000`, the same margin in both places: the size `neosproc` passes to `OSAlloc2` and `Nas_InitAudio`, and `audiomemory`'s size. All of it goes to the misc heap, about three quarters more than the console's. The builder reports the misc heap's size and use after `Nas_InitAudio`.
    - **jaudio's restart with no audio frames.** `second_game_main` (`second_game.c:19-39`) waits for `Na_CheckRestartReady` (`game64.c_inc:3567`), which reads the spec change's reply from `Nap_CheckSpecChange` (`sub_sys.c:355`). Only `CreateAudioTask`, which runs once per audio frame (`sub_sys.c:667`, the send at `:697-698`), sends that reply, and the program runs no audio frames. Under `SONAR_PORT` a Portability edit makes `Na_CheckRestartReady` return TRUE while `AG.frame_audio_task_count` is 0, since a jaudio that has run no frame has nothing to restart; once audio frames run (audio's step) the edit does nothing and jaudio's own reply decides. Running jaudio's frames headless, with the AI's DMA callback each retrace and the output discarded, belongs to that step.
  - **The system font,** linked into the executable (`JUTResFONT_Ascfont_fix12`), is converted by the build, as the importer converts data: `JUTResFont` reads its integers in place (`JUTFont.h:163-227`). `ac-font <in.bfn> <out.inc>` writes the converted bytes as the include `jsystem_font.c` reads, and replaces `port/CMakeLists.txt`'s `file(READ … HEX)`. Its conversion, `ac::convert_font` (`port/importer/font.hpp`, `font.cpp`), in the host's byte order:
    - the header: `mFileSize` and `mNumBlocks` (0x08, 0x0C); the 8-byte magic and the padding are kept;
    - each block from 0x20, walked by the console's sizes: `mMagic` and `mSize`, so `'INF1'`-style comparisons on the host see the same constants;
    - `INF1`: the six `u16` at 0x08 to 0x12;
    - `WID1`: the two `u16` at 0x08 and 0x0A; the widths are bytes, kept;
    - `GLY1`: the `u16` at 0x08 to 0x0E and 0x14 to 0x1E, the `u32` at 0x10; the texels from 0x20 are kept, in the console's order;
    - `MAP1`: every `u16` from 0x08 to the block's end.

    It refuses with `SL_ERROR_IO`: a magic that is not `FONTbfn1`, a block that runs past the file, a block count that does not match, a block it does not know, a `MAP1` of odd length.
  - **The program** (`port/adapter/main.c`): `ac_port --package <file> [--ticks <n>]`, `n` 3600 by default.
    - `sl_init` (app name `ac_port`, no log file), `sl_fs_init`, then the package mounted as `game:` with `SL_MOUNT_PACKAGE | SL_MOUNT_CASE_INSENSITIVE`, importer `ac`, version 1 (`ac::importer_version`).
    - `sl_os_start`, deterministic, with a fixed start calendar, 2001-12-14 12:00:00.000 (a Friday), the other fields as os.h counts them.
    - `sl_runtime_start`, deterministic, fixed ticks at the video rate, NTSC. The main thread is the tick thread throughout, since no game thread calls `sl_tick_wait`: its retrace waits begin ticks, and while it waits in os the runtime moves time (step 6e).
    - A retrace callback ends the run at the tick limit.
    - Then `ac_boot_main`, as the console's start-up called `main`, which never returns.
    - Wrong arguments print the usage and exit 2. A failure before `ac_boot_main` prints the call and `sl_result_string`, and exits 1.
- **Files** (ac-decomp-sonar, a branch from `port`):
  - `port/CMakeLists.txt`: the units and libraries above, the `ac_port` executable, `ac-font` and the font's build step, the tests;
  - new `port/adapter/main.c`, `dolphin_dvd.c`, `dolphin_vi.c`, `dolphin_pad.c`, `dolphin_gx.c`, `emu64_glue.c`, `game_inlines.c`, `include/port/gx_sink.h`;
  - `port/adapter/dolphin_os.c` (`OSInit`), `intrinsics.h`, `names.h`, `jsystem_font.c`'s comment;
  - new `port/importer/font.hpp`, `font.cpp`, `font_main.cpp`;
  - new `port/tests/font_test.cpp`, `port/tests/play_test.cmake`;
  - the game's sources the edits above name, and the SDK's GX units and headers (`__gx.h`, `GXPriv.h`, `GXVert.h`, `GXVert.c`, `GXInit.c`, `GXMisc.c`, `GXDisplayList.c`, `GXTransform.c`, and the units the host compile needs);
  - `port/README.md`.

  sonarlib: `src/base/alloc.cpp`; new `tests/unit/base/alloc_new_test.cpp`; `tests/CMakeLists.txt`; and the docs in Docs below.
- **Leaves out:**
  - emu64's entry points on the kit (step 6g), the GX front end (step 6h), audio's import and the sound, input, a window, saves (the cards stay in memory), and normal mode.
  - The paths past play's first frame: other scenes, the three retrace spin loops (`boot.c:418`, `JUTConsole.cpp:399`, `JUTException.cpp:557`), the Famicom emulator, the files the importer leaves unconverted.
  - The boot sound, skipped above. Allocations made with the host's C++ library on game threads go to JKR's heaps under the `operator new` rule; sonarlib's own go to the C allocator. If the proof run fails because a heap runs out, that is a gap.
- **Proof:**
  - **`base_alloc_new`** (sonarlib), a test program of its own because it replaces the global `operator new` and `delete` in every form, counting calls and forwarding to `malloc` and `free`: `sl_mem_alloc` and `sl_mem_free` through the system allocator, at alignments 1, 16, 64 and 4096, make no call to them and return blocks aligned as asked; a block freed is the one allocated.
  - **`ac_font`** (port, no disc): a font built byte by byte, worked out by hand, with one block of each kind, two `MAP1` entries and texels, converts to the host's values field by field, keeps its texels and widths, and each refusal above returns its result.
  - **`ac_port_play`** (port). It runs when `AC_DISC` names a disc. Otherwise `play_test.cmake` prints `ac_port_play: skipped, AC_DISC is not set`, which the test's `SKIP_REGULAR_EXPRESSION` matches, so the port keeps CMake 3.25 as its minimum (`cmake_language(EXIT)` is 3.29's). `play_test.cmake` runs `ac-import` from the disc into the build directory, then `ac_port --package <it>` twice.
    - Each run reaches play's first frame: the glue's `emu64_taskstart`, called when `game_class_p->exec == play_main` for the first time, prints one line, `ac_port: play tick <t> retrace <r> gx <bytes> dvd <reads> <bytes>`, to stdout (the tick and retrace counts, `ac_gx_bytes`, and the DVD glue's reads and bytes), flushes it, and ends the process with `_Exit(0)`.
    - The tick limit prints `ac_port: limit tick <t> retrace <r> gx <bytes> dvd <reads> <bytes>` and ends with `_Exit(1)`.
    - Both runs exit 0 and print the same `ac_port:` line.
  - **Gates:** the port's build with no new warnings and its `ctest`, with `ac_port_play` run on `orig/GAFE01_00`; the port's new files clang-format clean, with the decompilation's `.clang-format`; the matching build unchanged (`ninja` in the decompilation, every unit still matching); for the allocator, sonarlib's dev check-tests, ci-clang with no warnings and clang-format.
- **Docs:**
  - porting-model.md (Platform glue): the glue's generic shape for a GameCube port: DVD on a mounted package, the main thread bound in `OSInit`, VI and PAD on their kits, and the SDK's GX units on a sink until their seam files are converted.
  - porting-model.md (Statically linked modules): the `operator new` rule's sized and aligned forms, and that sonarlib's own allocations never reach it.
  - porting-model.md (64-bit and endianness): a pool the game sizes in console bytes for structures that are larger on the host is grown by a Portability edit, by a margin the port shows is enough.
  - `port/README.md`, the port's notes: how to build and run `ac_port`, the edits on the path, and what runs silent or does nothing.

#### Step 6g: emu64 on the kit

- **Does:** the port's emu64 glue records each of emu64's tasks into a frame on `kits/emu64`, so the program of step 6f records play's first frame on the null sink, with a frame hash fixed across runs. sonarlib gains the executable's static data ranges, for a kit's static lists, and `kits/emu64` the copy clear; the port gains the owner markers at `Actor_draw`, the edits on the kit's path, and the render module's start.
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **The executable's static data.** emu64's texture cache, and so the kit, takes a list as static when it lies in the executable's read-only or initialized data (`_f_rodata` to `_e_data`, `emu64.c:344-353`) or in a range `emu64_texture_cache_data_entry_set` registers. On the host the game is linked into the executable, so its static data, foresta's included, lies in the executable's image: `boot.c`'s registration of foresta's loaded module (`LoadLink`, `src/static/boot.c:213-224`) never runs once `LoadLink` calls `ac_foresta_main` (`:178-183`), and needs none. The image's data ranges are a host question any port of a kit with static lists asks, so `mem` answers it:

    ```c
    typedef struct sl_mem_range {
        const void* begin;
        const void* end;
    } sl_mem_range;
    /* The read-only and initialized data of the image holding sonarlib: the executable, which a statically linked
       game shares, or the shared library sonarlib is linked into. Neither its code nor its zero-initialized data.
       Writes the first max ranges, in address order, to out (out may be NULL when max is 0) and returns how many
       the image has; 0 where the host gives no way to read them (only ELF hosts do so far). Any thread. */
    SL_API uint32_t sl_mem_image_data(sl_mem_range* out, uint32_t max);
    ```

    On an ELF host the ranges are the image's loadable segments without execute permission, each from its run-time address for its file size, so a segment's zero-filled tail (`.bss`) is left out. `dump`'s image search (`src/core/dump/image.cpp`, `image_layout`) finds the image and gains them as `ImageLayout::data` and `data_count`, at most `max_writable_ranges`; a segment past that is not counted. A linker that puts read-only data in the code's segment leaves it out: lists there compile without models, as lists outside every range do, which the stats count.
  - **The copy clear.** GX clears the frame buffer as it copies it out, to the colour and depth `GXSetCopyClear` last set (`JFWDisplay.cpp:97`, in `prepareCopyDisp`; `mClearColor` and `mZClear`, set at `:36` and `:38`, then by `jsyswrap.cpp:497` and `JW_setClearColor`, `jsyswrap.cpp:339-350`). So each of emu64's tasks draws over the clear the copy before it left. `kits/emu64` takes it:

    ```c
    /* GXSetCopyClear's colour (R in bits 24 to 31, then G, B, A) and depth (24 bits, 0xFFFFFF far): the first view
       each later task adds clears to them, colour and depth. Until it is called, no view clears. */
    SL_API void sl_emu64_set_clear(sl_emu64* emu, uint32_t rgba, uint32_t z);
    ```

    The view's `clear_color` is each byte over 255, and its `clear_depth` `z` over 0xFFFFFF, with `SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH`. A task whose views all fail adds no clear. A NULL emu is ignored. `z` above 0xFFFFFF is taken as 0xFFFFFF.
  - **The entry points** (`port/adapter/emu64_glue.c`, replacing step 6f's no-ops; `emu64.c` stays out of the build):
    - The glue's `sl_emu64*` is made by the program (below). `emu64_init`, `emu64_set_ucode_info`, `emu64_set_first_ucode` and `emu64_cleanup` do no work: the kit's task is `emu64_init` and `emu64_taskstart` together, and its replay does not read the ucode table.
    - `emu64_taskstart(Gfx* gfx)`: `sl_frame_begin`, `sl_emu64_task` with `gfx` as `const sl_emu64_gfx*`, `sl_frame_submit`. The glue's static assertions hold the port's `Gfx` to `sl_emu64_gfx`'s size and its two words' offsets. A NULL frame from `sl_frame_begin` is counted, and the task skipped. The callers are `graph_task_set00` (`graph.c:125-131`), `dvderr_exec_dl` (`dvderr.c:801-805`) and `exec_dl` (`initial_menu.c:235-239`), each one frame.
    - `emu64_refresh` is `sl_emu64_refresh`. `emu64_texture_cache_data_entry_set(begin, end)` is `sl_emu64_static_range`.
    - `emu64_get_aflags` and `emu64_set_aflags` keep step 6f's array; `FrameCansel` stays false.
    - `ac_emu64_written(const void* begin, const void* end)` is `sl_emu64_written`, for the game's edits below.
  - **Owners.** An actor's draws are its owner's, so its joints match frame to frame by the actor, not by their order in the frame. An actor draws into several of the graph's eleven display lists (`GRAPH`'s `THA_GA` fields, `graph.h:60-73`): its lights, its model, its shadow (`Actor_draw`, `m_actor.c:243-266`). Owners nest within each list as the lists are run, and core takes each owner once a frame, so each list gets an owner of its own:
    - **The owner** of an actor in list `i` (0 to 10, in `GRAPH`'s field order) is `(offset << 4) | (i + 1)`, `offset` the actor's address less main memory's base (`sl_dolphin_os_memory_base`), so owners, and the frame hash, are the same from run to run. An actor outside main memory gets no markers, counted in the glue's `unowned`.
    - **A marker** is one `Gfx`: `w0` is `G_NOOP` (0x00) in bits 24 to 31 and `SL_EMU64_TAG_OWNER` in bits 16 to 23, `w1` the owner, or 0 to close (`gfx.h`, `SL_EMU64_TAG_OWNER`).
    - **`Actor_draw`** opens before its first call (`Global_light_read`) and closes after the shadow (`:263-265`), as a Portability edit: `ac_emu64_owner_open(graph, actor, &marks)` writes an opening marker at each list's head and keeps where each was written; `ac_emu64_owner_close(graph, &marks)` takes back the marker of each list whose head is still just past it, setting the head back to the marker, and writes a closing marker at the head of each other list. So a list the actor did not draw into is left as it was. `marks` is a glue structure of the eleven positions on `Actor_draw`'s stack.
    - **Forgetting:** `Actor_dt` (`m_actor.c:165`), which every actor's removal runs (`Actor_info_delete`, `:811`, and `:453`), calls `ac_emu64_forget_actor(actor)` first, as a Portability edit: the eleven owners go to `sl_emu64_forget`, so a later actor at the same address starts unmatched.
  - **`Mtx_t`.** `typedef long Mtx_t[4][4]` (`include/PR/gbi.h:1135`) is 16 words of s15.16, 0x40 bytes: 8 words of integer halves, then 8 of fractions, each word two elements, the first in its high 16 bits. With the host's 64-bit `long` it is 0x80 bytes, so the Portability edit makes it `s32` under `SONAR_PORT`, and the glue asserts `sizeof(Mtx)` 0x40.
    - **Words, not halves.** The type is words, and most of the game writes it as words: `guMtxF2L` (`mtxutil.c:10-19`), `gdSPDefMtx` (`gbi_extensions.h:898`, used by `Mtx_clear`) and the static matrices (`initial_menu.c:47-80`). On a little-endian host a word's 16-bit halves lie in the other order from the console's, so a reader that takes the matrix as 16-bit halves, as `N64Mtx_to_DOLMtx` and the kit's replay do (`replay.cpp:459-476`), swaps each pair of elements. So `kits/emu64` reads a matrix as its 16 host-order 32-bit words: element `k` (0 to 15, element (r, c) of the DOL rows at `4c + r` as now) has its integer part in the high half of word `k / 2` when `k` is even and the low half when odd, read as s16, and its fraction in the same half of word `8 + k / 2`, as u16. The perspective test reads element 15's integer part, the low half of word 7, as a u16, which is what the console's `(*mtx)[1][3]` gives. On a big-endian host this reads the bytes as the console does. The kit's tests (`emu64_test.cpp`, `record_test.cpp`) build their matrices as words the same way, and a comment at the read says why.
    - **The half writers.** Five functions write or read the matrix through 16-bit halves: `_MtxF_to_Mtx` (`sys_matrix.c:533-536`) and `Matrix_MtxtoMtxF` (`:674-676`) through `u16` pointers; `suMtxMakeTS` (`:924`), `suMtxMakeSRT` (`:966`) and `suMtxMakeSRT_ZXY` (`:1035`) through a union of `s16 intPart[4][4]` and `u16 fracPart[4][4]`, the first mixing those writes with word writes. Each gets a Portability edit that does the same through the 32-bit words: the element's integer part to or from the high or low half of word `k / 2`, its fraction word `8 + k / 2`. The three `suMtxMake*` functions are not on this step's path (the weather's and effects' matrices); their edits are made here so no matrix writer is left reading the halves in the other order. The packed-word writers and the static data above are left as they are.
  - **A singular normal matrix.** A joint whose matrix is singular, an actor scaled to 0 say, has a normal matrix that is not finite, which `sl_xform_set_normal` refuses as a problem. The recorder sets no normal matrix for such a joint, so the transform's own matrix stands in (`render.h`), and does not count it as a refusal: the scale is the game's, and the joint draws nothing visible. The joint's transform is recorded as now. `record_test.cpp` proves a joint scaled to 0 records with `refused` 0 and no problem.
  - **Settled from the build** (the builder's choices, kept): a display list whose buffer is NULL (`graph_ct` never builds the two line lists) gets no owner markers; a marker is written without a room check, as the game's own `NEXT_DISP` writes; the count of tasks whose `sl_frame_begin` gave no frame goes to stderr, and only when it is nonzero; the `limit` line, printed when a run stops at its tick limit, ends with the same fields as the `play` line; `sl_render_init` runs right after `sl_init`; `ac_emu64_start` is declared in `emu64_glue.h`; a pending copy clear goes on the first view that is added.
  - **`lat_atena_v`** (`m_address_ovl.c:11`) is initialized data the game rewrites at run time: `mAD_address_draw_init` (`:421-448`) sets vertices' `ob[1]` from the page's entry count. A Portability edit after its loop calls `ac_emu64_written` over the array, so the programs that load it compile again.
  - **The copy clear's edit:** `prepareCopyDisp` calls `ac_emu64_set_clear(mClearColor, mZClear)` next to `GXSetCopyClear` (`JFWDisplay.cpp:97`), as a Portability edit; the glue packs the colour and calls `sl_emu64_set_clear`. Since the clear is set while one task's frame is copied, it applies from the next task, as GX's clear applies to the next frame.
  - **The program** (`port/adapter/main.c`), after `sl_init` and before `sl_os_start`, on the main thread:
    - `sl_render_init` on the null sink, with `SL_RENDER_HASH_FRAMES`, `max_views` 256, the other limits at their defaults;
    - `sl_emu64_create`, with `SL_EMU64_VALIDATE` under a new option `--validate`;
    - `sl_emu64_static_range` for each range `sl_mem_image_data` gives;
    - no `sl_render_present`: the null sink checks and hashes each frame at submit, and nothing is shown. A window, the presenter and the GPU sink are later steps'.

    The configuration [validation.md](validation.md) (Port goldens) sets for goldens, a virtual display on the GPU sink, is step 6n's; this step's run is headless, on the null sink, with no audio and no input, deterministic as step 6f's.
- **Files:**
  - sonarlib: `include/sonar/mem.h`; `src/core/dump/image.hpp`, `image.cpp`; `src/core/mem/arena.cpp` or a new `src/core/mem/image.cpp` for `sl_mem_image_data`; new `tests/unit/core/mem_image_test.cpp`; `tests/unit/core/c_headers.c` if it lists mem.h's declarations; `kits/emu64/include/sonar/emu64/emu64.h`, `src/emu64.cpp`, `src/record.hpp`, `src/record.cpp`, `src/replay.cpp`, `tests/emu64_test.cpp`, `tests/record_test.cpp`, `tests/replay_test.cpp`; the CMake files that list them.
  - The port (a branch from step 6f's): `port/adapter/emu64_glue.c`, `main.c`, new `include/port/emu64_glue.h`; `port/CMakeLists.txt` (`sonar::kit_emu64`); `include/PR/gbi.h`; `src/system/sys_matrix.c`; `src/game/m_actor.c`; `src/game/m_address_ovl.c`; `src/static/JSystem/JFramework/JFWDisplay.cpp`; `port/tests/play_test.cmake`; `port/README.md`.
- **Leaves out:** presenting, a window and the GPU sink; the GX seam, so `JFWDisplay`'s, J2D's and `m_play`'s own GX draws, the EFB copies included, still go to step 6f's discarding sink (step 6h); the differential test (steps 6i and 6j); goldens (step 6n); owners other than actors (players and the camera's targets are actors; effects, the field and the sky draw unowned until step 9's snap counts show they need owners); `sl_emu64_destroy` at exit, as the program ends with `_Exit`.
- **Proof:**
  - **`mem_image`** (sonarlib): an initialized static array and a `const` one lie in a range `sl_mem_image_data` gives, and a zero-initialized static array, a function and a heap block in none; the ranges are in address order and do not overlap; a `max` below the count writes `max` and returns the count; on a host that is not ELF it returns 0 and the test checks only that.
  - **`kit_emu64`:** a task after `sl_emu64_set_clear(0xFF000080, 0xFFFFFF)` with two views presents its first view clearing colour (1, 0, 0, 128/255) and depth 1, and its second not clearing (`sl_resolved_frame`'s `views`); before any `sl_emu64_set_clear` no view clears; a `z` above 0xFFFFFF clears to 1; a NULL emu does nothing.
  - **`ac_port_play`** (port) prints, at play's first frame, after its task's submit: `ac_port: play tick <t> retrace <r> gx <bytes> dvd <reads> <bytes> hash <16 hex digits> instances <n> compiles <n> holes <vertex>/<list> cpu <n> refused <n> views <overflows> invalid <frames_invalid> problems <problems> overflows <overflows> unowned <n>`, from `sl_render_frame_hash`, `sl_emu64_get_stats` and `sl_render_get_stats`. The test runs `ac_port` twice and once with `--validate`:
    - all three exit 0 and print the same line, so the frame matches run to run, and no static list on the path was drawn stale;
    - `instances` is above 0, the hash is not 0, and `invalid`, `views` and the render module's `overflows` are 0;
    - `refused` and `problems` are reported as they are; the builder lists each refusal's and problem's cause. A cause in sonarlib's kit or core is a gap, which stops the step; one the spec names as a later step's (an S2DEX command the replay does not run, say) is noted.
  - **Gates:** sonarlib's dev check-tests, ci-clang with no warnings (`ctest --test-dir build/ci-clang`), clang-format; no GPU sink change, so no asan-gpu. The port's build with no new warnings and its `ctest` with `ac_port_play` run on `orig/GAFE01_00`; the matching build unchanged.
- **Docs:**
  - rendering.md (Retained models, the emu64 paragraphs): the copy clear, the static ranges from `sl_mem_image_data`, owner markers per display list, a matrix read as host-order words, and a singular normal matrix left unset, written so that any port of emu64 can follow them.
  - porting-model.md (Platform glue): a kit's static data from the executable's image.
  - `port/README.md`: the run's frame line and `--validate`.

#### Step 6h: the GX seam

- **Does:** the SDK's GX units, compiled on the host since step 6f, now feed the GX front end. Their command bytes go to `sl_gxf_commands`, and the front end records its draws into the same frame as the kit's. One frame runs from `JW_BeginFrame` to `JW_EndFrame`: JFWDisplay's clear and fader, J2D, `JUTResFont` and the rest of the seam files draw around emu64's task, as they did on the console. `tools/seam-audit` gets its first form. The port's `seam-policy.toml` lists every file the build compiles that uses GX, and the audit runs as a port test.
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **One frame for both recorders.**
    - On the console, the GX draws of a frame fall on both sides of emu64's task (`jsyswrap.cpp`, `JW_BeginFrame` and `JW_EndFrame`):
      - `JW_BeginFrame` runs JFWDisplay's `endFrame` and `beginRender`. These copy the previous frame out with its clear (`exchangeXfb_double`, `JFWDisplay.cpp:127-154`), or draw `clearEfb`'s quad, then `preGX`.
      - Then `graph_task_set00` runs emu64's task (`graph.c:125-131`).
      - `JW_EndFrame` runs `endGX`: the fader, `JUTDbPrint`, the console and the process bar, then `GXFlush` (`JFWDisplay.cpp:202-226`).
    - Step 6g's `emu64_taskstart` began and submitted a frame of its own. Here the frame moves out to the two functions, as Portability edits:
      - `JW_BeginFrame` calls `ac_frame_begin()` after `FrameDrawing = true`.
      - `JW_EndFrame` calls `ac_frame_end()` after `endRender`.
    - The glue's frame (`port/adapter/dolphin_gx.c`, declared in `include/port/gx_sink.h`):
      - **`ac_frame_begin`** is `sl_frame_begin`. A NULL frame is counted in `refused_frames`, and the frame's records are skipped while its GX commands are still decoded. A begin while a frame is open is counted in `nested` and ignored.
      - **`ac_frame_end`** hands the sink's bytes to the front end, records them, and calls `sl_frame_submit`. An end with no frame open is counted in `nested` and does nothing.
      - **`emu64_taskstart`** hands the sink's bytes to the front end and records them, then calls `sl_emu64_task` into the open frame. With no frame open, the task is counted in `outside` and skipped. Its callers, `graph_task_set00`, `dvderr_exec_dl` and `initial_menu`'s `exec_dl`, each run inside a `JW_BeginFrame` and `JW_EndFrame` pair (`initial_menu.c:390-394`, `dvderr.c:923-935`).
      - Step 6g's count of tasks whose `sl_frame_begin` gave no frame, on stderr, goes: the begin is `ac_frame_begin`'s now, counted in `refused_frames`.
      - **A record** is the frame's first record, `sl_gxf_record`, or a later one, `sl_gxf_record_more` (below). So in an ordinary frame the front end's views come first: the clear, and on the first frames `clearEfb`'s quad. The kit's views follow, and then the front end's again (the fader and the 2D).
      - Frames with no task, such as boot's (`src/main.c:41-42` and `:55-56`), hold only the front end's draws.
      - GX commands decoded while no frame is open go to the next frame's first record.
  - **The frame's clear.**
    - GX clears the EFB as it copies a frame out. The front end leaves copies to the XFB to record, and `sl_gxf_record`'s first view clears to the copy clear registers (`gx_frontend.h`). The registers were written through the sink by `prepareCopyDisp`'s `GXSetCopyClear` (`JFWDisplay.cpp:100`), so those are the copy's values.
    - Step 6g's edit there (`ac_emu64_set_clear`) and its glue function are removed. The kit draws over the front end's clear and clears nothing.
    - `sl_emu64_set_clear` stays in the kit for ports with no GX seam.
  - **The front end's records** (`gx-frontend`):

    ```c
    /* Records the draws gathered since the last record into frame, after what has been recorded into it so far, as
       sl_gxf_record does, except that no view clears and the meshes of this frame's earlier records are kept: all
       are released at the next sl_gxf_record. For a front end that shares a frame with other recorders, such as a
       port's kit; call it only after an sl_gxf_record into the same frame. Adds nothing when nothing was gathered.
       SL_ERROR_NOT_FOUND as for sl_gxf_record. */
    SL_API sl_result sl_gxf_record_more(sl_gxf* gxf, sl_frame* frame);
    ```

    - `sl_gxf_record` changes in two ways:
      - With nothing gathered, it still adds its first view, clearing, with the current projection, viewport and scissor, so a frame whose draws are all another recorder's is cleared.
      - Textures and copy targets age by `sl_gxf_record`s, one a frame, not by records (`texture_records_kept`).
    - `sl_gxf_recorded_vertices` gives the last record's vertices, of either kind.
    - A NULL front end or frame returns `SL_ERROR_INVALID_ARGUMENT` from both.
  - **The sink** (step 6f's `ac_gx_write_*`):
    - Bytes outside a display list are counted in `ac_gx_bytes` as before, and appended to a buffer that grows.
    - At each `GXFlush`, and before each record, the buffer goes to `sl_gxf_commands` and is emptied.
    - Errors count in the glue's `gx_errors`, and the first is logged with its offset (`sl_log`). An error is any of: a result other than `SL_GX_DL_OK`, bytes dropped because the buffer could not grow, or a hand-over on a thread that is not a game thread (`sl_os_thread_current()` gives id 0; those bytes are dropped).
    - The front end is created at the first hand-over. Its memory callback is below, and `max_vertices` is 0.
    - **Threads.** AC begins frames on several game threads: the main thread (`mainproc`, `src/main.c:41-42` and `:55-56`), `initial_menu`'s (`initial_menu.c:390`), the graph thread (`graph.c:125`) and whichever runs `dvderr`. The console had one CPU and one FIFO, and core os's CPU model runs one game thread at a time, so they share the sink, the front end and the frame as recording does: from the game threads, one at a time ([rendering.md](rendering.md), Threads). `gx_frontend.h`'s rule that a front end belongs to the thread that created it becomes that rule: one thread at a time, the render module's game thread role.
    - Display lists keep their buffers. `GXCallDisplayList` writes the list's address, and the front end reads the list through memory.
  - **GX's addresses** (`ac_gx_address`, `ac_gx_pointer`, the front end's memory callback):
    - **The space.** A GX address is 32 bits. The registers that take a memory address as 32-byte blocks hold 24 bits of them (`formats/gx` `texture.cpp:346`, the texture's image; `gx_frontend.cpp:1162`, the copy's destination; `:710`, the preload's source): 512 MiB. The array bases and `GXCallDisplayList` take all 32. The SDK's units write only 21 bits of the image and copy fields, 64 MiB, since the console's memory is smaller, and the port's main memory is not: `AC_MAIN_MEMORY_SIZE` is 96 MiB (`dolphin_os.c:287-288`), the console's 24 MiB scaled for 64-bit structures, and the image's data ranges add some 20 MiB. So the sites that write or read those fields with `ac_gx_address` or `ac_gx_pointer` take the register's 24 bits, as Portability edits: `GXInitTexObj` and `GXInitTexObjData` (`GXTexture.c:216-220`, `:327-331`), `GXGetTexObjAll` (`:376`), and the two copy destinations (`GXFrameBuf.c:486-492`, `:551-556`); the builder lists any other site that writes or reads an address field narrower than its register. Main memory lies at 0 to its size (`sl_dolphin_os_memory_size`). After it come the ranges `sl_mem_image_data` gives (step 6g), in address order: the static data the seam files draw from (`clear_z_TX`, `JFWDisplay.cpp:359`; the system font, `jsystem_font.c`). The layout rules:
      - Range `i` starts at the end of the one before it, rounded up to 32, plus its begin's offset within 32 bytes. So a host pointer and its GX address agree in their low five bits, and 32-byte-aligned data stays aligned.
      - A range that would end past `0x20000000` is not mapped. It is logged at start-up with its size, and its pointers count as unmapped.
      - `OSInit` builds the table once main memory exists, before any thread but the main one runs, and it is read-only after.
    - **The functions.**
      - `ac_gx_address(pointer)` is the pointer's GX address when it lies in main memory or a mapped range. Otherwise it is 0, counted in `unmapped`, as in step 6f. A null pointer is no address: it gives 0 and is not counted.
      - `ac_gx_pointer(address)` turns an address back, or gives NULL.
      - The memory callback gives the host pointer for `address` when `[address, address + size)` lies within one region, and NULL otherwise. The front end counts a NULL as out of reach.
    - **The TLUT.** The front end masks a TLUT load's address to 25 bits (`gx_frontend.cpp:694`, as Dolphin does). So `GXInitTlutObj`'s site (`GXTexture.c:607`) writes `ac_gx_tlut_address(pointer)`: `ac_gx_address`, with an address at or past `0x02000000` counted as unmapped too. Main memory comes first so that a palette the game loads into its heaps, which fill from main memory's start, lies in reach; a palette past 32 MiB is counted, not truncated.
    - **Zero-initialized statics** lie in no range: `m_play`'s `gxbuf` and `prbuf` (`src/game/m_play.c:48-49`), for one. Their pointers count as unmapped.
    - **`__GXInitGX`'s placeholder bases.** At boot, `__GXInitGX` sets every array's base to `gx` (`GXInit.c:271-273`), its own state (`&gxData`, a zero-initialized static, `GXInit.c:11-12`), and nothing reads an array before the game sets it. A Portability edit in that loop passes NULL, so the placeholders count as no address and `unmapped` stays a count of pointers the game draws from.
  - **`m_play`'s EFB copy.**
    - `copy_efb_to_texture` (`m_play.c:652-662`) builds its copy into a GX display list and calls that list from emu64's display list (`gGXCallDisplayList`, `gbi_extensions.h:926`). So on the port it reaches the kit, whose replay does not run GX lists (`replay.cpp:108`); that is step 10's, with J2D and EFB copies.
    - Its GX calls write into the list's buffer through the sink, as step 6f has them.
    - It runs only when the prerender submenu or the frame-buffer wipe starts (`m_play.c:749-753`), not on the path.
  - **`famicom.cpp`'s GX calls** compile and go to the sink like the rest. They are unreachable: `famicom_init` returns -1 under `SONAR_PORT` (`famicom.cpp:1648-1650`). The policy lists the file as transitional with that note. `ks_nes_draw.cpp` is not built (`port/CMakeLists.txt:37`).
  - **The seam audit, first form** (sonarlib `tools/seam-audit/audit.hpp`, `audit.cpp`, `main.cpp`: `sl-seam-audit`, built with `SONAR_BUILD_TOOLS`).
    - **Invocation:** `sl-seam-audit --policy <seam-policy.toml> --commands <compile_commands.json> --root <dir>`.
    - **The translation units:**
      - Each entry of `compile_commands.json` names one: its `file`, absolute or relative to its `directory`.
      - The tool reads the JSON with a reader of its own for what that file holds. That covers objects, arrays and strings with their escapes. Numbers, `true`, `false` and `null` are skipped.
      - A file named twice counts once. A file outside `--root` is skipped and counted.
    - **The policy** is in core's TOML subset (`src/core/runtime/toml.hpp`): no arrays, so lists are blank-separated strings. Paths cannot be keys, so each entry is a table with a name of its own:

      ```toml
      [category.GX]
      names = "GX"                            # identifier prefixes
      headers = "dolphin/gx.h dolphin/gx/"    # include paths: the same, or under a prefix ending in '/'

      [file.jfw_display]
      path = "src/static/JSystem/JFramework/JFWDisplay.cpp"  # from --root; a directory ends in '/'
      category = "GX"
      kind = "transitional"   # transitional: a seam file still on the SDK; sdk: the SDK's own units; glue: the port's
      note = "the frame's clear and copy; the 2D's port and fader"
      ```

      - A key the tool does not know is an error, and so is a `kind` other than those three.
      - The longest `path` that holds a file decides its entry.
    - **The scan:**
      - Each translation unit's own text is scanned, with comments and string and character literals blanked. Nothing is preprocessed, so both branches of a Portability edit count. Headers are not scanned.
      - **Included sources.** A decomp often builds one unit out of several source files: `jsyswrapper.cpp` includes `jsyswrapper_main.cpp` (`src/static/libjsys/jsyswrapper.cpp:20`), and AC's actors include `.c` and `.c_inc` files. So a quoted `#include` of a file that is not a header (its extension is not `.h`, `.hh`, `.hpp`, `.hxx` or `.inl`) is followed:
        - The path resolves as the compiler resolves a quoted include: the including file's directory, then the command's `-iquote` and `-I` directories in order (`-I dir` and `-Idir`; from `arguments`, or from `command` split at blanks with double quotes kept together), relative to `directory`. The first file that exists is the one.
        - The included file is scanned as a file of its own: its uses, lines and entry are its own path's, not the unit's. It is scanned once however many units include it, and its own includes are followed the same way.
        - One that resolves nowhere, or outside `--root`, is not scanned; it counts in `skipped`.
        - The audit's unit test covers it: a listed included file is neither unlisted nor stale, and an unlisted one is reported at its own path and line.
      - A **name** of a category is an identifier made of one of its prefixes followed by an upper-case letter or a digit: `GXBegin` and `GXColor`, but not `GX_TF_CI4`. The game's display-list data carries those constants for emu64 in some 1,600 files, and they are no call into GX.
      - A **call** is a name followed, after blanks, by `(`.
      - An **include** is an `#include` whose path matches one of the category's headers.
      - A file **uses** a category when it holds a name of it or an include of it.
    - **The report**, to stdout:
      - `unlisted <path>:<line> <name or header>`: one line per file that uses a category with no entry for it, giving the first use.
      - `stale <entry> <path>`: one line per transitional entry whose files no longer use its category.
      - Then one line per category: `seam <category> transitional <files> calls <sites> sdk <files> glue <files> unlisted <files> stale <entries> skipped <files>`. `calls` counts the call sites in transitional files.
      - It exits 0 when nothing is unlisted or stale, 1 otherwise, and 2 on wrong arguments or an input it cannot read or parse, naming the file and line.
      - So a new use fails until the policy lists it, and a converted file fails until its entry goes. *Seam complete* is `transitional 0`.
    - **Left for later steps:** porting-model.md's other reports (portability patterns, declared edits by kind) and categories other than GX. The format serves those categories, but Animal Crossing's policy lists GX alone in this step.
  - **The port's policy** (`port/seam-policy.toml`):
    - category `GX`;
    - `src/static/dolphin/` as `sdk`;
    - `port/adapter/` as `glue`;
    - every other file the build compiles that uses GX as `transitional`, each with a note saying what it does with GX:
      - the files that call it: `JFWDisplay.cpp`, `J2DGrafContext.cpp`, `J2DOrthoGraph.cpp`, `JUTResFont.cpp`, `JUTVideo.cpp`, `JUTGraphFifo.cpp`, `m_play.c`, `shutdown.c`, `famicom.cpp`;
      - the files that name its types or include its header: `JFWSystem.cpp`, `JUTException.cpp`, `JUTXfb.cpp`, `jsyswrap.cpp`, `jsyswrapper_main.cpp`, `famicom_emu.c`, `dvderr.c`;
      - and any other the audit finds.

    The port's CMake sets `CMAKE_EXPORT_COMPILE_COMMANDS`, and its test `ac_seam_audit` runs `sl-seam-audit` over its build, with no disc.
- **Files:**
  - sonarlib:
    - `gx-frontend/include/sonar/gx_frontend.h`, `src/gx_frontend.cpp`, `tests/gx_frontend_test.cpp`, `tests/gx_frontend_c.c`;
    - new `tools/seam-audit/audit.hpp`, `audit.cpp`, `main.cpp`; `tools/CMakeLists.txt`;
    - new `tests/unit/tools/seam_audit_test.cpp`; `tests/CMakeLists.txt`.
  - The port (a branch from step 6g's):
    - `port/adapter/dolphin_gx.c`, `dolphin_os.c` (`OSInit`'s table), `emu64_glue.c`, `main.c`, `include/port/gx_sink.h`, `include/port/emu64_glue.h`;
    - `src/static/jsyswrap.cpp`, `src/static/JSystem/JFramework/JFWDisplay.cpp` (step 6g's edit removed);
    - `src/static/dolphin/gx/GXTexture.c`, `GXFrameBuf.c`, `GXInit.c` (the placeholder bases);
    - `port/CMakeLists.txt`, new `port/seam-policy.toml`, `port/tests/play_test.cmake`, `port/README.md`.
- **Leaves out:**
  - XFB copies and presenting (step 9).
  - GX lists inside emu64's display lists, so `m_play`'s EFB copy (step 10).
  - Owners for the front end's draws. Its transforms take the place ids of a frame with no owner open, which interpolation blends as it does any unowned draw.
  - Uses of GX inside headers' inline functions, which the audit does not scan.
  - Other audit categories and reports.
  - The front end's own stats.
- **Proof:**
  - **`gx_frontend`** (sonarlib):
    - an `sl_gxf_record` and an `sl_gxf_record_more` of two draws each, into one frame on the null sink, give the frame's views in that order (`sl_resolved_frame`'s `views`), with only the first clearing. The frame is valid at submit with both records' meshes, and the next frame's `sl_gxf_record` releases them;
    - an `sl_gxf_record` with nothing gathered adds one view, clearing to the clear registers with the current viewport;
    - an `sl_gxf_record_more` with nothing gathered adds none;
    - a texture used in one frame and not after stays cached for `texture_records_kept` frames however many `sl_gxf_record_more` calls each makes;
    - NULL arguments return `SL_ERROR_INVALID_ARGUMENT`.
  - **`tools_seam_audit`** (sonarlib), on files the test writes to a temporary directory with a `compile_commands.json` of absolute and relative entries:
    - a call and a type name count, and a constant (`GX_TRUE`) does not;
    - names in comments and strings do not count;
    - an include counts;
    - a directory entry covers its files, and the longest path wins;
    - an unlisted file is reported at its first use's line and exits 1;
    - a transitional entry with no use is stale and exits 1;
    - a file named twice counts once;
    - a file outside the root is skipped;
    - the summary line's counts are worked out by hand;
    - an unknown key, an unknown kind and malformed JSON each exit 2.
  - **`ac_seam_audit`** (port): the port's policy passes, `stale 0`, `unlisted 0`. The builder reports the summary line.
  - **`ac_port_play`** (port) prints at play's first frame, after the submit of the frame that holds play's first task, step 6g's line with five counts added: `… unowned <n> gx-errors <n> unmapped <n> outside <n> nested <n> refused-frames <n>`. The test runs `ac_port` twice and once with `--validate`:
    - all three exit 0 and print the same line;
    - `gx-errors`, `unmapped`, `outside`, `nested`, `refused-frames`, `invalid`, `views` and `overflows` are 0;
    - `instances` is above 0;
    - the builder lists `refused` and `problems` with their causes, as in step 6g. One in the front end, the kit or core is a gap.

    The builder also reports the address table: main memory's size, each range's size and GX address, and any range left unmapped.
  - **Gates:**
    - sonarlib's dev check-tests, ci-clang with no warnings, and clang-format. There is no GPU sink change, so no asan-gpu.
    - The port's build with no new warnings, and its `ctest` with `ac_port_play` run on `orig/GAFE01_00`.
    - The matching build unchanged.
- **Docs:**
  - porting-model.md:
    - The transitional GX front end: the sink handed over at each flush; one frame from the game's frame begin to its end, shared with the kit through `sl_gxf_record_more`; the frame's clear as the front end's; GX's address space of main memory and the image's data ranges.
    - Seam audit: its first form as built, and the policy's format.
  - validation.md: the seam audit as a port test, as built.
  - rendering.md: where it says the front end records once a frame.
  - `gx_frontend.h`'s header comment: the thread rule above, and `sl_gxf_record_more`.
  - `port/README.md`: the frame, the policy and the audit test.

#### Step 6i: frame captures

- **Does:** core can flatten a submitted frame into a capture: every draw's triangles in clip space, with the colors and texture coordinates its combiner reads, after lighting and the coordinate generators, and each draw's material, values and textures by description and content. Two captures compare triangle by triangle, and the first difference is named by triangle, vertex and field. A capture depends only on what was recorded, not on the sink, so two recorders that draw the same thing in different ways, such as a kit with GPU skinning, lighting and generators and the GX front end with everything done on the CPU, give equal captures. Step 6j's differential test is built on it. Nothing here is Animal Crossing's.
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **The flag.** `SL_RENDER_CAPTURE_FRAMES 0x4u` (render.h, `sl_render_desc.flags`). With it:
    - The renderer keeps a copy of each mesh's vertices and indices from `sl_mesh_create`, freed when the mesh is destroyed; NULL data is kept as zeros, as the GPU sink has it. Frame meshes are read from the frame.
    - Each texture's content hash is taken at `sl_texture_create` (below); its texels are not kept.
    - `sl_frame_submit` builds the frame's capture on the game thread, after the sink's checks. Building a capture allocates: the module's "nothing allocates after init" (render.hpp) gains this exception, with the flag only.
    - Without the flag, nothing is copied, hashed or built, and every capture function behaves as below.
    - The frame hash is the same with the flag and without it, and the sinks never see captures.
  - **Labels** (`include/sonar/render_capture.h`):

    ```c
    /* Labels the draws recorded after it in frame, until the next label: a recorder's own value, such as the address
       of the command that made them, for captures to report. Each frame starts at 0. Instances' draws take the label
       current at sl_frame_instance. Sinks and the frame hash ignore labels. A NULL frame or one not being recorded is
       ignored, counted as other frame calls count a refused call. Game thread. */
    SL_API void sl_frame_label(sl_frame* frame, uint64_t label);
    ```

  - **A capture** (`include/sonar/render_capture.h`):

    ```c
    /* A vertex as the combiner reads it. */
    typedef struct sl_capture_vertex {
        float clip[4];        /* position in clip space */
        float normal[3];      /* in view space, unit length; 0 where the draw has no normals */
        uint8_t color[2][4];  /* rasterized colors 0 and 1, RGBA8 */
        float texcoord[8][2]; /* texture coordinates 0 to 7, divided by q */
    } sl_capture_vertex;

    /* A texture by content. */
    typedef struct sl_capture_texture {
        uint64_t hash; /* its content (below); 0: a copy target, or no texture */
        uint32_t width, height, levels;
        uint32_t flags; /* SL_TEXTURE_* */
    } sl_capture_texture;

    /* A draw by description. material.combiner points to combiner, or is NULL for the fixed function, and
       material.debug_name is NULL. */
    typedef struct sl_capture_draw {
        uint32_t draw;     /* the frame's draw, counted in record order with instances' draws among them */
        uint32_t view;     /* index into sl_capture.views */
        uint64_t label;    /* sl_frame_label's */
        sl_primitive primitive;
        uint32_t normals;  /* 1: the mesh has normals */
        sl_material_desc material;
        sl_combiner_desc combiner;
        sl_combiner_params params;
        sl_vec4 color;
        uint32_t texture_count;
        sl_capture_texture textures[SL_DRAW_MAX_TEXTURES];
        sl_sampler_desc samplers[SL_DRAW_MAX_TEXTURES];
    } sl_capture_draw;

    /* One triangle, line or point of a draw, in the order the draw's range gives them. */
    typedef struct sl_capture_triangle {
        uint32_t draw;         /* index into sl_capture.draws */
        uint32_t vertex_count; /* 3; 2 for a line; 1 for a point */
        sl_capture_vertex v[3];
    } sl_capture_triangle;

    typedef struct sl_capture {
        uint64_t serial; /* the frame's */
        const sl_view_desc* views;
        uint32_t view_count;
        const sl_capture_draw* draws;
        uint32_t draw_count;
        const sl_capture_triangle* triangles;
        uint32_t triangle_count;
        uint32_t skipped; /* draws left out: particle sets, and draws the sink's checks refused */
        uint32_t copies;  /* the frame's copies, which are not captured */
    } sl_capture;

    /* The capture of the last frame submitted, or NULL: without SL_RENDER_CAPTURE_FRAMES, before the first submit,
       when it was taken already, or when out of memory. The caller owns it. A capture not taken is freed at the
       next submit. Game thread. */
    SL_API sl_capture* sl_capture_take(void);
    /* Frees a capture. NULL is ignored. Any thread. */
    SL_API void sl_capture_free(sl_capture* capture);
    ```

  - **What a capture holds.**
    - Draws in record order, one `sl_capture_draw` each, but for particle sets, draws whose `draw_ok` the sink left 0, and draws of a mesh with no position the GPU sink can draw (`gpu_sink.cpp`'s `mirror_layout`), counted in `skipped`. The views are the frame's, as recorded.
    - **Attributes** are read as `mirror_layout` reads them: one in a format it treats as absent (a color, normal, binormal or tangent in UINT8X4; a texture coordinate other than FLOAT2 or SNORM16X2) is absent here too.
    - **Lights** are read as the GPU sink reads them: a zero light, or one past the draw's count, adds nothing; a light's direction is the view's rotation times its transform's z axis, not made unit length; the ambient and material registers are the draw's parameters', or 0 without parameters.
    - **Positions:** the view's projection times its camera's view times the vertex's transform (the draw's first, or its joint's for a mesh with joints) times the position, read as the GPU sink reads it. The current frame's matrices, as a present at alpha 1 shows them; the material's depth offset, anchors and the display's aspect are not applied.
    - **Normals:** in view space, as `sl_combiner_lighting` has them, through the transform's normal matrix where `sl_xform_set_normal` gave one. 0, with `normals` 0, where the mesh has none.
    - **Colors:** what the combiner's stages read as rasterized colors. With lighting channels (`channel_count` 1 or 2), the channels evaluated per vertex as `sl_combiner_lighting` documents, with the draw's ambient and material registers and lights: color 0 from COLOR0 and ALPHA0, color 1 from COLOR1 and ALPHA1, or zero with one channel. With `channel_count` 0, the mesh's color 0 and color 1, saturated and rounded to 0 to 255, and 0 where the mesh has none, as the GPU sink's combiner reads them. For the fixed function, color 0 is the mesh's color, white without one, saturated and rounded as above (the draw color is kept apart, in the description), and color 1 is zero.
    - **Texture coordinates:** with generators, each generator's coordinates as `sl_combiner_texgen` documents, through the draw's texture matrices and post matrices and, for emboss, its lights; without, the mesh's sets 0 to 7, 0 where missing. Each set's s and t are divided by q where it is projected and q is not 0. The division is per vertex, not per fragment.
    - **The draw's description,** normalized so that what is evaluated into the vertices is not compared twice:
      - The material as the module keeps it (render/sink.hpp's `Material`): blend, cull, flags, alpha cutoff, blend equation, depth compare and depth offset.
      - The combiner with its stages and indirects past their counts zeroed, and `texgen_count`, `texgens`, `channel_count` and `lighting` zeroed.
      - The parameters with `ambient` and `material` zeroed, and each `texcoord_size` component of 0, s and t apart, replaced by the logical width or height of the texture the first reader of that set samples: the stages below their count whose texture is not `SL_COMBINER_NO_TEXTURE`, in order, then the indirects below their count. A reader whose slot is empty, or whose texture is not alive, gives 1, as the GPU sink has it; a set nothing reads keeps 0. All zero for the fixed function.
      - The draw color, zeroed for a combiner material, which ignores it.
      - Each bound texture by content, and its sampler. Texture xforms and lights are not kept: they are in the vertices.
    - **A texture's content hash:** `sl_hash` from seed 0, over its width, height and level count as three 32-bit values, then every level as RGBA8 as the GPU sink samples it: R8 as r, r, r, r, RG8 as r, r, r, g, RGB565 and BC1 through `texture_convert.hpp`'s decoders. So equal texels in different formats hash equal. A copy target's hash is 0: copy targets compare by size alone.
  - **Comparing** (`include/sonar/render_capture.h`):

    ```c
    #define SL_CAPTURE_IGNORE_VIEWS 0x1u     /* the target, viewport and scissor of a triangle's view */
    #define SL_CAPTURE_IGNORE_MATERIAL 0x2u  /* the material and combiner */
    #define SL_CAPTURE_IGNORE_PARAMS 0x4u    /* the combiner parameters */
    #define SL_CAPTURE_IGNORE_TEXTURES 0x8u  /* the textures and samplers */
    #define SL_CAPTURE_IGNORE_COLORS 0x10u   /* the vertex colors and the draw color */
    #define SL_CAPTURE_IGNORE_TEXCOORDS 0x20u
    #define SL_CAPTURE_IGNORE_NORMALS 0x40u

    typedef struct sl_capture_tolerance {
        float clip;      /* per component, times the larger of 1 and |w| of a's vertex */
        float normal;    /* per component */
        uint32_t color;  /* per channel */
        float texcoord;  /* per component */
        uint32_t ignore; /* SL_CAPTURE_IGNORE_* */
    } sl_capture_tolerance;

    typedef enum sl_capture_field {
        SL_CAPTURE_SAME = 0,
        SL_CAPTURE_COUNT = 1,     /* one capture ends: triangle is the shorter's count */
        SL_CAPTURE_PRIMITIVE = 2, /* the primitive or vertex count */
        SL_CAPTURE_VIEW = 3,
        SL_CAPTURE_MATERIAL = 4,
        SL_CAPTURE_PARAMS = 5,
        SL_CAPTURE_DRAW_COLOR = 6,
        SL_CAPTURE_TEXTURE = 7, /* index: the slot */
        SL_CAPTURE_SAMPLER = 8, /* index: the slot */
        SL_CAPTURE_POSITION = 9,
        SL_CAPTURE_NORMAL = 10,
        SL_CAPTURE_COLOR = 11,   /* index: color 0 or 1 */
        SL_CAPTURE_TEXCOORD = 12 /* index: the set */
    } sl_capture_field;

    typedef struct sl_capture_difference {
        sl_capture_field field;
        uint32_t triangle; /* the same index in both */
        uint32_t vertex;   /* 0 to 2, in a's order; 0 for the fields before POSITION */
        uint32_t index;    /* as the field says; 0 otherwise */
        uint32_t draw[2];  /* a's and b's sl_capture.draws index, UINT32_MAX past the end */
    } sl_capture_difference;

    /* Compares two captures' triangles in order: 1 when every triangle agrees within tolerance, else 0 with the first
       difference in difference, when it is not NULL (zeroed on 1). NULL tolerance: the defaults. Two NULL captures
       agree; one NULL and one not differ at COUNT. Any thread. */
    SL_API int sl_capture_compare(const sl_capture* a, const sl_capture* b, const sl_capture_tolerance* tolerance,
                                  sl_capture_difference* difference);
    ```

    - **Triangles, not draws.** The GX front end merges consecutive equal draws and a kit may split them, so the comparison walks both triangle lists together and compares each triangle's draw by value, not draw counts or indices.
    - **The order of the fields** within a triangle: primitive and vertex count; the view (target, viewport and scissor, exactly; clears and cameras are not compared, the cameras being in the positions); the material and combiner, the parameters, the draw color, the textures slot by slot (hash, size, levels and the copy-target flag, every slot to SL_DRAW_MAX_TEXTURES, an empty slot all zero) and the samplers of the bound slots, each exactly; then the vertices.
    - **Vertices.** A triangle agrees in any rotation of its vertices that keeps the winding: the first rotation, from 0, whose three positions all agree is used for the rest of the vertex fields; with none, the difference is POSITION at the first vertex of rotation 0 that disagrees. Lines and points are compared in their order. Then per vertex, in order: the normal, only where both draws have normals; colors 0 then 1, by channel, each only where a's combiner reads it (a stage below its count whose channel is `SL_COLOR0A0` or `SL_COLOR1A1`), or color 0 alone for a fixed-function draw; and the texture coordinates of the sets a's combiner reads (a stage below its count whose texture is not `SL_COMBINER_NO_TEXTURE`, or an indirect below its count), or set 0 for a fixed-function draw that binds slot 0. A color no stage reads is not on screen, and recorders make it differently: the GX front end gives color 1 color 0's value with fewer than two channels, where core gives zero with one channel.
    - **The defaults:** `clip` 1/1024, `normal` 1/256, `color` 1, `texcoord` 1/4096, `ignore` 0. A value that is not a number agrees only with another that is not.
- **Files:**
  - `include/sonar/render.h` (the flag); new `include/sonar/render_capture.h`.
  - `src/core/render/render.hpp`, `renderer.cpp`, `render_api.cpp`, `frame.hpp` (labels), `sink.hpp` (the kept mesh data and texture hash); new `src/core/render/capture.hpp`, `capture.cpp`; `src/core/CMakeLists.txt`.
  - new `tests/unit/core/render_capture_test.cpp`; `tests/unit/core/render_c.c` (includes `render_capture.h` as C); `tests/CMakeLists.txt`.
  - new `gx-frontend/tests/gx_frontend_capture_test.cpp`; `gx-frontend/CMakeLists.txt`.
- **Leaves out:**
  - Port code: the differential test is step 6j's.
  - Copies, counted only; clears; per-fragment work (the combiner's stages, fog, the alpha test and the blend), compared by description; perspective-correct division.
  - What presenting adds: interpolation between frames, anchors and the display's aspect, the render scale.
  - A file format for captures, and tools that read them.
  - The GPU sink, which is unchanged.
- **Proof:**
  - **`core_render_capture`** (new, unit tier, null sink):
    - **Evaluation against a baked frame.** Frame A draws an instance of a model whose mesh has two joints, normals and a lit channel (SPOT attenuation, CLAMP diffuse, one light, the ambient from the register and the material from the vertex), and one projected matrix generator from the position through a texture matrix and a post matrix. Frame B draws the same triangles as a frame mesh already in world space, one identity transform, the same camera, the channels' results as its colors with `channel_count` 0, and the coordinates divided by q as set 0 with no generators. The two captures agree with the defaults; normals are not compared, as B has none. The light, matrices and colors are chosen so each expected value is worked out by hand, in comments, and frame B's mesh carries those values; the test also checks two of A's vertices against them field by field.
    - **Differences are named.** A copy of a capture with one vertex's color 1 green changed by 2 differs at COLOR, index 1, at that triangle and vertex; by 1, it agrees. The same for a position past and within the clip tolerance, a texture coordinate, a normal, and a sampler; a capture with one triangle more differs at COUNT.
    - **Rotations.** A triangle recorded as (1, 2, 0) agrees with (0, 1, 2); (0, 2, 1) differs at POSITION.
    - **Textures by content.** One image as RGBA8 and as RGB565 (texels exact in both) agree, an R8 image and its RGBA8 r, r, r, r agree, and one texel changed differs at TEXTURE with its slot. Two copy targets of one size agree.
    - **Merged draws.** Two consecutive draws of two triangles each agree with one draw of the four.
    - **Skipped and kept.** A particle set and a draw the sink refuses are counted in `skipped`; a line and a point draw give vertex counts 2 and 1.
    - **Labels.** Draws after `sl_frame_label` carry it, an instance's draws the label current at its call, and the next frame starts at 0.
    - **The flag.** Without it, `sl_capture_take` gives NULL. With it, a second take gives NULL, and after two submits a take gives the second frame's serial. One frame recorded with the flag and without it hashes the same.
  - **`gx_frontend`'s capture test** (new source in the `gx_frontend` test): a GX stream drawing a lit, textured triangle pair, with a position matrix, a perspective projection, one light on channel 0, a matrix generator through a texture matrix and an RGB565 texture, and stages that read color 0 alone, goes through the front end; the same scene is recorded natively with `sl_combiner_lighting`, a generator and the texture created from the same decoded texels. The two captures agree with the defaults, ignoring the material and the parameters, whose combiners are not what this test compares.
  - `render_c.c` compiles `render_capture.h` as C.
  - **Gates:** dev check-tests, ci-clang with no warnings, clang-format. The GPU sink is unchanged, so no asan-gpu.
- **Docs:**
  - rendering.md: a "Captures" section after "Copies, render targets and readbacks": the flag, what a capture holds and how captures compare, labels.
  - validation.md: Differential tests names captures as the comparison.
  - render.h's flag comment, and render.hpp's allocation rule.

#### Step 6j: the emu64 differential test

- **Does:** with `--diff`, `ac_port` draws every emu64 task twice from the same game state: through the kit, as every run does, and through the original emu64 (`src/static/libforest/emu64/emu64.c`), built into the program beside it, drawing through the SDK's GX units into a second GX front end. Each of the two goes into a frame of its own, captured as step 6i has it, and the two captures are compared. A difference is named by its tick, triangle, vertex and field, and by the kit's display list and command that drew it. Without the flag, nothing of the reference runs and the run's line is step 6h's but for the hash, which the fixes the test led to move (What the first run found, below). This answers the roadmap's question 4 for the path from boot to play's first frame ([decisions.md](decisions.md) R21).
- **Settled here,** from the list in [Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens):
  - **The reference in the program.**
    - `emu64.c` is a unit of `ac_game` again: `port/CMakeLists.txt` drops it from `replaced_sources`, and it builds as the console's build has it, as C++ (`configure.py`, `-lang=c++`), with the files it includes (`emu64_utility.c`, `emu64_print.cpp`).
    - **Its C entry points** keep the console's code and take other names, through the source's compile definitions as `boot.c`'s `main` does (`port/CMakeLists.txt`): `emu64_init`, `emu64_cleanup`, `emu64_taskstart`, `emu64_set_ucode_info`, `emu64_set_first_ucode`, `emu64_refresh`, `emu64_texture_cache_data_entry_set`, `emu64_set_aflags`, `emu64_get_aflags` and `FrameCansel` each become `emu64_ref_` followed by the rest of the name after `emu64_` (`emu64_ref_init`, …), and `FrameCansel` `emu64_ref_FrameCansel`. The macros rename the class's members of the same names within the unit too, which is harmless: nothing else includes `emu64.hpp`. The glue keeps the game's names (`emu64_glue.c`), so nothing collides. The game reads `FrameCansel` (`jsyswrap.cpp:327`) and nothing writes it, so the glue's stays the game's and the reference's stays 0.
    - **The 64-bit edits,** each a Portability edit under `SONAR_PORT`:
      - **The texture address** (`emu64.c:4131`): `now_setimg.setimg2.imgaddr = (u32)this->seg2k0(…)` casts through `(uaddr)`. The port's `Gsetimg2` keeps the address whole (`port/adapter/include/port/gbi_extensions_views.h`); the cast cut it to 32 bits.
      - **N64 matrices** (`emu64_utility.c:182-195`, `N64Mtx_to_DOLMtx`, called at `emu64.c:4318` and `:4321`): read as the kit reads them (step 6g; `kits/emu64/src/replay.cpp`), by host-order 32-bit words, element `k`'s integer half `(s16)(w[k / 2] >> (k & 1 ? 0 : 16))` and its fraction `(u16)(w[8 + k / 2] >> (k & 1 ? 0 : 16))`, in place of the halfword pointers, which take the halves in the wrong order on a little-endian host.
      - **The fill color** (`emu64.c:4173-4176`, `dl_G_SETFILLCOLOR`): the console's `*(u16*)&color`, the word's high half, is `(u16)(this->gfx.setcolor.color >> 16)`.
      - **`tmem_swap`** (`include/libforest/emu64/emu64.hpp:638`): `ofs / blk_siz` is `sl_int_divwu(ofs, blk_siz)` (`sonar/legacy_math.h`), as the kit's `texconv.cpp` has it: the console's `divwu` gives 0 where the host traps.
      - **RGBA16 texels** (`emu64.c:824-832`, `texconv_tile`): the source, console-order bytes (step 6c leaves texels as they are), is read with `sl_load_be16` and the converted texel written with `sl_store_be16` (`sonar/base/endian.h`). The other formats there copy bytes or words in order and are left as they are.
      - **N64 palettes** (`emu64.c:897-901`, `tlutconv_rgba5551`): the source is a host-order `u16` and is read as it is; the converted entry is written with `sl_store_be16`, the order GX reads. `tlutconv_ia16` (`:903-910`) is left: `tlutconv_new` refuses IA16 before it.
      - **Dolphin palettes** (`emu64.c:3651-3735`, `dl_G_LOADTLUT`, both the `type == 2` path and the `isDolphin` image path): the console hands GX the game's palette as it lies, and the game's palettes are host-order `u16`s (step 6c converts them in place; the rest are the program's literals). So the edit copies the `count` entries with `sl_store_be16` into the reference's palette buffer (below), from the bottom up, from the address the console hands GX (the `type == 2` path's 32-byte-aligned `aligned_addr`), each copy rounded up to 32 bytes so the next stays aligned, and hands GX the copy, as the kit's `sl_emu64_load_palette` does. The buffer starts over at each task, where the `.bss` cache does (`emu64.c:679-680`). A copy that does not fit, or any copy before `emu64_ref_set_buffers`, is not made, its load is skipped, and the reference counts it (`emu64_ref_palette_overflows()`, the count since start).
      - **The static ranges** (`emu64.c:353`, `texture_cache_select`): `_f_rodata` to `_e_data` are not in the host's link. The test is against the executable's data ranges (`sl_mem_image_data`), as `main.c` gives them to the kit, each half-open as the kit's are, where the console's `<= _e_data` takes in the byte after the data, which holds no texture.
      - **Kept as they are:** the debug-only `(s32)` pointer differences (`emu64.c:2122-2123`, inside `EMU64_WARNF`, empty with `DEBUG` 0); `primdepth`'s halves (`:4193`, never read); the 32-bit narrowing in prints and `convert_partial_address`.
      - **The build:** `emu64.hpp`'s four `fastcast_float` keep the console's `register`, which C++17 refuses; the unit takes `-Wno-register` in `port/CMakeLists.txt`, as the game's C++ units take `-Wno-narrowing`. The `%08x` prints of a `uaddr` in `emu64_print.cpp` (`:61-116`) pass `(u32)` of it, as `:56` and `:98` already narrow; on the console `uaddr` is `u32`, so the casts compile to the same code there and need no guard ([porting-model.md](porting-model.md), Edits that only the port needs). The unit also takes `-Wno-write-strings` and `-Wno-enum-compare`, which the console's compiler accepted: emu64's name tables (`emu64.c:91-277`), `panic`'s parameters (`emu64.hpp:550`, through `EMU64_ASSERTLINE` and `emu64_utility.c:18`) and `warningString` (`emu64.c:5155`) take string literals as `char*`, and `combine_auto` compares an alpha argument with `GX_CC_ZERO` (`emu64.c:1252`, the decomp's `@BUG`). Const-qualifying or casting them would put many more edits in emu64's code than the warnings are worth. Any other warning the unit gives is a gap; `fdlibm.h`'s `__P` redefinition, which every unit gives, is not the unit's.
    - **Its texture buffers.** `texture_buffer_data` and `texture_buffer_bss` (`emu64.c:35-36`, 0xC000 and 0x400 bytes) are zero-initialized statics, outside GX's address space (step 6h, Zero-initialized statics), and emu64 hands GX the textures and palettes it converts into them. A palette must lie below 0x02000000 (`ac_gx_tlut_address`), and main memory, 96 MiB, comes first in the space. So under `--diff` `OSInit` takes the two buffers and the palette buffer (0x8000 bytes, GX's largest palette) from the bottom of the arena, after `sl_dolphin_os_memory_create` and before anything else allocates, each 32-byte aligned, and gives them to the reference through `emu64_ref_set_buffers(data, bss, palettes, palettes_size)`, a function the edit adds to `emu64.c` that points the two caches' start, current and end at the first two (`texture_cache_data` and `texture_cache_bss`, `emu64.c:63-82`) and keeps the third. Under `SONAR_PORT` the two arrays go. So a `--diff` run's heaps start 0x14400 bytes later than a default run's; both runs are deterministic, and the kit and the reference see the same state within one.
  - **The calls the glue drops today, forwarded.** Under `--diff` (`ac_diff_enabled()`, set by `main.c` before boot):
    - `emu64_refresh`, `emu64_texture_cache_data_entry_set` and `emu64_set_aflags` are forwarded at once, after the glue's own work. The builder checks that none of the three writes GX; one that does is a gap. `emu64_get_aflags` stays the glue's.
    - `emu64_init`, `emu64_set_ucode_info` and `emu64_set_first_ucode` are kept: init as a flag, the other two with their arguments. Every caller runs `emu64_init`, the task and `emu64_cleanup` back to back (`graph.c:126-130`, `dvderr.c:802-804`, `initial_menu.c:236-238`), and emu64's own calls write GX. So the reference runs them inside the switch (below), in the console's order: `emu64_ref_init` when init was called since the last task, `emu64_ref_set_ucode_info` and `emu64_ref_set_first_ucode` when they were, each with its last arguments, then `emu64_ref_taskstart`, then `emu64_ref_cleanup`. The glue's `emu64_cleanup` forwards nothing.
  - **The reference's GX bytes, kept apart** (`port/adapter/dolphin_gx.c`, `include/port/gx_sink.h`):
    - **A second front end,** `ref_gxf`, created as the first is (`hand_over`), at the first switch.
    - **`ac_gx_reference_begin()`:** hands the sink's bytes to the main front end, as `ac_gx_flush` does; copies the main front end's state into `ref_gxf` (`sl_gxf_get_state`, below, then `sl_gxf_set_state`), so the reference starts from the registers GX has; saves the SDK's GX state (`*gx`, `GXInit.c:11-12`, a `struct __GXData_struct`); and sends every later hand-over to `ref_gxf`.
    - **`ac_gx_reference_end(frame)`:** hands the sink's bytes to `ref_gxf`, records them into `frame` with `sl_gxf_record` (its first view clears, which captures do not compare), restores `*gx`, and sends hand-overs to the main front end again. So the game's next GX calls write what they would have without the reference, and the main front end never sees the reference's bytes. A refused record counts as in step 6h.
    - `ref_gxf`'s texture memory is its own: the reference's TLUT loads (`emu64.c:3686-3687`, `:3720-3721`) and nothing of the main front end's. The builder checks the reference preloads no texture (no `GXPreLoadEntireTexture`); one that does is a gap.
  - **The front end's state** (`gx-frontend`):

    ```c
    /* Gives the GX state: the registers, the vertex state and XF memory (SL_GXF_XF_MEMORY_WORDS words), each where
       its pointer is not NULL. With sl_gxf_set_state, it copies one front end's state into another. Texture memory
       and the draws gathered are not part of it. A NULL gxf leaves the outputs as they are. */
    SL_API void sl_gxf_get_state(const sl_gxf* gxf, sl_gx_register_state* registers, sl_gx_vertex_state* vertex,
                                 uint32_t* xf_memory);
    ```
  - **The two frames from one game state.** Under `--diff`, `emu64_taskstart`:
    1. records the front end's draws so far into the game's frame (`ac_frame_task`, as now), then submits that frame early (`ac_frame_split`, below). A task outside a frame is counted in `outside` and skipped, as now, by both.
    2. **The kit's frame:** `sl_frame_begin`, `sl_emu64_task`, `sl_frame_submit`, `sl_capture_take`.
    3. **The reference's frame:** `sl_frame_begin`, `ac_gx_reference_begin`, the reference's calls in the order above, `ac_gx_reference_end(frame)`, `sl_frame_submit`, `sl_capture_take`.
    4. Compares the two captures, reports, and frees them.
    5. Begins the game's frame again (`ac_frame_split`'s second half): the front end's draws after the task, the fader and the 2D, go into it, and `ac_frame_end` records and submits it as now. Its first record is an `sl_gxf_record`, which clears.
    - So a `--diff` tick submits four frames, and the frame hash at play's first frame is the last's. A frame `sl_frame_begin` refuses, a capture `sl_capture_take` does not give, or a task in which `emu64_ref_palette_overflows()` grew counts in the line's `refused`, and that task is not compared. The kit runs first, as in every run, so the game state the reference reads is the one the kit read: neither writes the game's memory but for the reference's own buffers. The builder confirms it; a write is a gap.
    - `ac_frame_split(begin)` in `dolphin_gx.c`: with `begin` 0, submits the open frame and leaves the glue's frame open with no frame; with 1, takes a new one from `sl_frame_begin`, counting a refusal in `refused_frames`, and its next record is its first.
    - The render module starts with `SL_RENDER_CAPTURE_FRAMES` under `--diff` only.
  - **The ticks:** every task in a frame from boot to play's first frame, where the run ends. The program's end is step 6f's: at the submit of the frame that holds play's first task, now the fourth of that tick.
  - **The comparison:** `sl_capture_compare(kit, reference, NULL, &difference)`: the default tolerance, nothing ignored. A difference is a finding, not a failure to work around: the builder stops on the first and reports it, with the line below, and the settle decides whether the kit is fixed in this step or the test ignores it, with its reason.
  - **What the first run found.** The builder's first `--diff` run had 336 of 338 tasks differ, the first at tick 154. With all of what follows built, every task agrees: `ac_port: diff tasks 338 equal 338 different 0 refused 0 triangles 3976 skipped 0 0`. These are settled here:
    - **Representation, not rendering.** The first two differences are in fields no sink reads. So the capture leaves them out, as it leaves out what is evaluated into the vertices (`src/core/render/capture.cpp`; rendering.md, Captures):
      - **`SL_MATERIAL_UNLIT`:** the GX front end sets it on every material (`gx_frontend.cpp:411`) and the kit on none, and nothing in core or a sink reads it. A capture's material flags leave it out.
      - **The fog registers with fog off:** the kit's `set_fog` fills them as `GXSetFog(GX_FOG_NONE, …)` computes them (`kits/emu64/src/render_mode.cpp`), and the front end copies them only with fog on (`gx_frontend.cpp:956-957`). With the combiner's `fog` at `SL_FOG_NONE`, a capture's parameters have every `fog_` field zeroed. With `depth_texture` none, `depth_bias` is zeroed too, by the same rule (the front end copies it only with a depth texture, `:958-959`).
      - **Not an ignore flag:** neither is an `SL_CAPTURE_IGNORE_*` flag, since the parts left out are on screen in no sink, whatever the comparison's caller asks.
    - **Zero-initialized statics in GX's address space.** Under `--diff`, 38 pointers are unmapped. The reference's `GXInitTexObj` (`GXTexture.c:217`) is given the field's textures, which the game loads at run time into zero-initialized arrays (`earth_tex_dummy` and its kin, `src/game/m_bg_tex.c:34`, filled through `m_field_make.c:863`). The kit reads them through their host pointers. The reference reads them through GX's address space, which step 6h left without zero-initialized statics (step 6h, Zero-initialized statics). So the space now takes them, after the data:

      ```c
      /* The zero-initialized data of the image holding sonarlib, as sl_mem_image_data gives its initialized data:
         in address order, the first max ranges written to out and the count returned; 0 where the host gives no
         way to read them. Any thread. */
      SL_API uint32_t sl_mem_image_zero_data(sl_mem_range* out, uint32_t max);
      ```

      - **On ELF,** a range is each non-executable loaded segment's part past its file size (`p_filesz` to `p_memsz`). `image_layout` records these beside its data ranges (`src/core/dump/image.cpp`).
      - **`ac_gx_map_memory`** (`dolphin_gx.c`) maps them after the data ranges, by the same layout rules, the table's 16 ranges shared. This supersedes step 6h's note: a zero-initialized static's pointer is unmapped only where its range is not mapped.
      - **The static ranges** the kit and the reference's `texture_cache_select` take stay the initialized data alone, as the console's `_f_rodata` to `_e_data` leaves out `.bss`.
      - **A default run** maps more and draws the same: its line stays step 6h's.
    - **Tick 712** (play's first frame), the one task left: triangle 0's material, the first triangles of `grd_s_f_2_model` (`src/data/field/bg/acre/grd_s_f_2/grd_s_f_2.c:27`). Four things differ, and the builder's trace shows they are all of it. They are settled as follows:
      - **The depth compare, a front end bug.** `native_state` (`gx_frontend.cpp:402-465`) never sets `depth_compare` from the decoded `depth_func`, so every GX draw compares `LEQUAL`. emu64's `Z_CMP` sets `GX_LESS` (`emu64.c` zmode), as the kit has it (`render_mode.cpp`). Fixed here: with the depth test on and the function neither `NEVER` nor `ALWAYS` (handled already), `depth_compare` takes it: `LESS`, `EQUAL`, `LEQUAL`, `GREATER`, `NEQUAL`, `GEQUAL`. The front end's material key carries it (`MaterialKey`), so a gathered draw keeps it. The `gx_frontend` test checks each, and a gathered draw's.
      - **The alpha reference of an `ALWAYS` comparison, representation.** The kit's `set_alpha_test` zeroes it (`render_mode.cpp:70-80`), and the front end copies the register (`gx_frontend.cpp:248-254`), which emu64 fills from the blend color (`emu64.c:2362`). Neither is read. So the capture leaves it out as it leaves out fog with fog off: a combiner's `alpha_ref[i]` is zeroed where `alpha_comp[i]` is always or never true.
      - **A texture on a stage that reads no texel, representation, fixed in the kit.** The kit's `draw_combiner` binds a texture for every stage whose texture is set (`kits/emu64/src/material.cpp:378-416`). The front end binds one only for a stage whose inputs read `TEXC` or `TEXA` (`reads_texture`, `gx_frontend.cpp:179-182`, `:940-952`). The kit does as the front end does: such a stage takes `SL_COMBINER_NO_TEXTURE`, and nothing is bound for it. That takes a binding the combiner never samples out of the kit's draws, and its texture coordinate size with it. The front end's description agrees with its bindings too: `combiner_of` (`gx_frontend.cpp`, about `:231`) gives such a stage `SL_COMBINER_NO_TEXTURE` in place of its texmap, where it bound nothing already. The stage keeps its texture coordinate, which an indirect stage's offset reads; the indirect stages' own textures are unchanged. The `gx_frontend` test checks a stage with a texmap that reads no texel.
      - **Each section's textures, a kit bug.** `Recorder::instance` binds the tiles once, as they stand at the model's end (`record.cpp:329-337`, `:422-441`), so every section of an instance draws with the last section's textures. Fixed here: a section's tile bindings are taken when its material is (`replay.cpp:620-621`, the section's first draw) and kept with it. The kit's test gets an instance whose two sections load different textures and draw with their own.
      - **The play line moves.** These fixes change what the default run draws, so step 6h's hash `6e0a566910e35caa` is replaced. `ac_port_play` proves that its three runs give one line, with every field but the hash as step 6h's. The new reference line, which the port's README gives too, has hash `4b6269a823855fb9`: `ac_port: play tick 712 retrace 712 gx 514337 dvd 227 6686462 hash 4b6269a823855fb9 instances 48 compiles 920 holes 3/832 cpu 3 refused 0 views 0 invalid 0 problems 0 overflows 0 unowned 5 gx-errors 0 unmapped 0 outside 0 nested 0 refused-frames 0`.
    - **Tick 712, triangle 1012: the decal offset, carried two ways.** The kit puts emu64's decal offset in the material (`depth_offset`, Depth offset in rendering.md; `kits/emu64/src/material.cpp`). The reference's `set_position` moves the vertices instead, so their z over w is 0.0001 lower and the material has none. Both put the fragments at one depth. So a capture folds the offset into the positions, as the GPU sink folds it into the clip matrix: clip z gains `depth_offset` times w, and the material's `depth_offset` is zeroed. The draw's other fields are compared as before. rendering.md's Captures says so in place of "without depth offsets". The `render_capture` test checks that a draw with an offset and one with its vertices moved by it compare equal, and that two offsets that differ by more than the tolerance do not.
    - **Tick 712, triangle 1033: the combine emu64 draws with.** The kit has two stages and the reference one. The kit's second stage only passes the previous stage through: `combine_auto` keeps such a cycle, through the `GX_CC_ZERO` bug at `emu64.c:1252`, and `combine_tev` drops it. emu64 copies each command before it runs it (`emu64.c:5599`). `dl_G_SETCOMBINE` (`:3893-3926`) draws a plain combine by its plain words, through `combine_manual` and `combine_auto`, and then `replace_combine_to_tev` rewrites the command in the list (`:1094-1235`) as `G_SETCOMBINE_TEV`, which later runs draw by `combine_tev` (`:3928`), or `G_SETCOMBINE_NOTEV`, which `:3860` draws plain again. So a plain combine draws plain the first time emu64 runs it and as its rewrite from then on, until the game writes the list again. The reference had run this list before and read the TEV words. The kit does what emu64 does, without writing the list:
      - **It remembers the plain combines it has run, by command address,** as emu64's rewrite is kept in memory: two programs over one list share what was run. Only commands in static lists are remembered. A list that is not static is the game's to build again each time, and emu64 finds it plain each time.
      - **A remembered command draws as its rewrite would:** by `combine_tev` with the words `replace_combine_to_tev` would write when its test passes, and plain otherwise (NOTEV). An unremembered one draws plain and is remembered after the draw.
      - **A range the game marks written (`sl_emu64_written`), or whose hash fails, forgets the commands in it,** as the game's write would undo emu64's rewrite. `sl_emu64_task` keeps what it remembers across tasks; `emu64_init`'s reset (`sl_emu64_textures_reset` and the replay's) does not clear it, as emu64's rewrites outlive it.
      - Under `--diff`, a program that compiles again after the reference's rewrite reads the `G_SETCOMBINE_TEV` words themselves, as now, and draws as emu64 does.
      - **The kit's test:** a plain combine whose test passes draws plain at its first replay and by `combine_tev` at its second, a second program over the same list included; one whose test fails draws plain both times; a range marked written draws plain again; a list that is not static draws plain each time.
      - **The default run's hash, as built, did not move.** Play's task draws 39 combines as their rewrites, one of them with fewer stages, and its instances' materials are the same with and without the rule; the builder did not find why the one's draws leave the hashed frame as it was. Without the rule, the `--diff` run differs again at triangle 1033.
    - **`compiles 923`** under `--diff`, against 920 without, is not the heaps' move. The reference rewrites the display lists it runs, as the console's emu64 does: `dl_G_SETCOMBINE` turns the command into `G_SETCOMBINE_TEV` or `G_SETCOMBINE_NOTEV` in place (`replace_combine_to_tev`, `emu64.c:1094-1235`, `:3923-3925`). After the next `emu64_refresh`, the kit's three programs over those lists fail their hash and compile again. Kept as it is: it is the console's own emu64 behaviour, a later task on the console reads the rewritten commands too, and the kit reads them as it reads every command. So under `--diff` the kit also replays the rewritten forms, which a default run never shows it. The count is not compared.
    - **The frame hash depends on where the heaps lie.** Carving the reference's buffers from the arena without `--diff` gives the same compiles and a different hash (`b0908703fcfa577c`). Left for step 6n, whose goldens must say what a hash may depend on.
  - **The report.** A kit draw's label (`sl_frame_label`, below) is the host address of the command that made it. The glue names it:
    - in one of the task's eleven lists (`emu64_glue.c`'s `list_fields`, of `game_class_p->graph`, between the list's `buf_p` and `head_p`): the list's field name less `_thaga` and the command's index, `polygon_opaque 412`;
    - in main memory or an image data range: `static` and its GX address, found as `ac_gx_address` finds it but not counted;
    - else `unknown`.
    - For each task that differs, one line: `ac_port: diff tick <tick> triangle <t> vertex <v> field <field> index <i> kit <draw> <name> reference <draw>`, `<field>` in lower case (`position`, `texcoord`, …), at most 16 such lines a run.
    - At the end, before the play line: `ac_port: diff tasks <n> equal <n> different <n> refused <n> triangles <n> skipped <n> <n>`, the triangles summed over both captures of the equal tasks, the skipped counts the kit's and the reference's.
  - **Labels in the kit** (`kits/emu64/src/record.cpp`, `replay.hpp`): the recorder calls `sl_frame_label` before each record of an instance (the address of its model's first operation's command, `Program::operations[Model::first_op].gfx`), a CPU draw (its operation's command: `CpuDraw` gains `const sl_emu64_gfx* gfx`) and a rectangle (`Rect::commands`). Labels change neither the frame nor its hash, so every run's line stays as it was.
  - **The flag:** `ac_port --package <file> [--ticks <n>] [--validate] [--diff]`. Without it, no reference code runs, the render module has no captures, and the line is the default run's (`ac_port_play`, below).
- **Files:**
  - sonarlib:
    - `gx-frontend/include/sonar/gx_frontend.h`, `src/gx_frontend.cpp`, `tests/gx_frontend_test.cpp`, `tests/gx_frontend_c.c`;
    - `kits/emu64/src/record.cpp`, `replay.hpp`, `replay.cpp`; the kit's test (labels);
    - `src/core/render/capture.cpp`, `tests/unit/core/render_capture_test.cpp` (the fields left out);
    - `kits/emu64/src/material.cpp` and `record.cpp` with their tests (a stage's texture, a section's bindings, a plain combine drawn as emu64 draws it); `gx-frontend/src/gx_frontend.cpp` and its test (the depth compare);
    - `include/sonar/mem.h`, `src/core/dump/image.hpp`, `image.cpp`, `src/core/mem/image.cpp`, `tests/unit/core/mem_image_test.cpp`, and `tests/unit/core/c_headers.c` if it lists mem.h's declarations (`sl_mem_image_zero_data`).
  - The port (a branch from step 6h's):
    - `src/static/libforest/emu64/emu64.c`, `emu64_utility.c` (the 64-bit edits and `emu64_ref_set_buffers`);
    - `port/adapter/emu64_glue.c`, `dolphin_gx.c`, `dolphin_os.c` (the buffers), `main.c`, `include/port/gx_sink.h`, `include/port/emu64_glue.h`;
    - `port/CMakeLists.txt`, new `port/tests/diff_test.cmake`, `port/seam-policy.toml` (one transitional entry, `src/static/libforest/emu64/`: `emu64.c` calls GX, and `emu64_utility.c` and `emu64_print.cpp`, which it includes, name GX's types), `port/README.md`.
- **Leaves out:**
  - Goldens and Dolphin (step 6n).
  - Ticks past play's first frame: the run ends there, as every run does but step 6n's goldens until input replays.
  - GX lists inside emu64's display lists: the kit's replay does not run them (step 10), and the reference does (`emu64.c:3363`). None is on the path (step 6h).
  - Moving the reference out of `ac_port`, which M6's done list needs once the port's build links no GX front end (Seam complete, step 10; [M6](#m6-first-port-animal-crossing)).
- **Proof:**
  - **`gx_frontend`** (sonarlib): a front end given another's state with `sl_gxf_get_state` and `sl_gxf_set_state`, after commands that set registers, a vertex format and XF memory, decodes the same draw from the same bytes as the first: equal `sl_gxf_recorded_vertices` and resolved draws; NULL outputs are skipped; a NULL front end changes nothing. The C header test compiles the declaration.
  - **The kit's test** (sonarlib): a task with an instance, a CPU draw and a rectangle, on the null sink with `SL_RENDER_CAPTURE_FRAMES`, gives draws labeled with those commands' addresses, and the same frame hash as without labels.
  - **`render_capture`** (sonarlib): two draws that differ only in `SL_MATERIAL_UNLIT`, in a `fog_` field with fog off, or in `depth_bias` without a depth texture compare equal; with fog on, a `fog_` field that differs is a `params` difference.
  - **`mem_image`** (sonarlib): a zero-initialized static array lies in a range `sl_mem_image_zero_data` gives and in none of `sl_mem_image_data`'s, and an initialized one in none of the zero ranges; the ranges are in address order and do not overlap; a `max` below the count writes `max` and returns the count; on a host that is not ELF it returns 0.
  - **`ac_port_diff`** (port, `diff_test.cmake`, skipped without a disc as `ac_port_play` is): `ac_port --diff` exits 0 at play's first frame with `tasks` above 0 and `different 0` and `refused 0`. The builder reports the line, and the play line of the same run.
  - **`ac_port_play`**: the three runs print one line, step 6h's but for the hash, which the kit's and front end's fixes move (above).
  - **`ac_seam_audit`**: `stale 0`, `unlisted 0`, with emu64's directory listed.
  - **Gates:** sonarlib's dev check-tests, ci-clang with no warnings, and clang-format, with no asan-gpu (no GPU sink change); the port's build with no new warnings and its `ctest` on `orig/GAFE01_00`; the matching build unchanged.
- **Docs:**
  - validation.md, Differential tests: the emu64 test as built: the flag, the ticks, the two frames, the comparison, the report.
  - rendering.md, emu64's paragraph: the kit's labels. Captures: the material flags and parameters left out.
  - porting-model.md, the GX address space: the zero-initialized ranges after the data. `mem.h`: `sl_mem_image_zero_data`.
  - `gx_frontend.h`: `sl_gxf_get_state`.
  - `port/README.md`: `--diff` and the test.

#### Step 6k: a window

- **Does:** `ac_port --window` opens a window and shows Animal Crossing in real time, from boot on, with its pads on the keyboard and gamepads, until the window is closed. Input needs no new work: the port's PAD glue reads `kits/pad`; headless runs just never start it. Sound is step 6l's (`--window` below, Sound). Every other run stays step 6j's: headless, deterministic, silent, on the null sink, with the same play line. Two things make it possible:
  - **sonarlib:** in normal mode, the runtime's idle driver fires each retrace on time while the tick thread waits in os. Step 6e left this out.
  - **The port:** boot's main moves off the process's main thread onto a game thread of its own, which starts the runtime. The main thread stays outside the CPU model and presents, as [architecture.md](architecture.md) and [time-and-interpolation.md](time-and-interpolation.md) (Game-thread mode) have it.
- **Why:** run in normal mode today, the program hangs at boot. The tick thread, boot's main thread, spends its life waiting on queues in os (`msleep(2500)`, `boot.c:262`; `mainproc`'s loop on `irqMgrMsgQueue`). Every other thread waits on the retrace interrupt or on what it wakes. In normal mode a retrace fires only inside a wait that drives (`runtime.h`, Retraces), so none fires. A window needs normal mode, since its pacing runs on the host's clock (`sl_loop_desc.window`, `runtime.h`). The presenter is for the main thread (`render.h`, `window.h`), and the main thread is boot's today.
- **Settled here:**
  - **Who fires retraces in normal mode:** step 6e's driver thread, `sl-idle-driver`, now started by `sl_runtime_start` whenever os runs, in either mode, and joined by `sl_runtime_stop` as before. Deterministic mode keeps step 6e's driver loop unchanged. In normal mode the loop is:
    1. Wait until the tick thread is a game thread, created or attached, in `SL_OS_THREAD_WAITING` or suspended (`os::wait_tick_waiting`, below). Other game threads may be running: the console's video interrupt came whatever its CPU was doing.
    2. Sleep, outside the runtime's lock, until the next retrace's deadline on the runtime's host clock. Neither `driving_` nor `idle_step_` is set during the sleep, so a tick thread that wakes meanwhile drives its own waits, as it would without the driver.
    3. At the deadline, fire the retrace only if no thread drives ticks and the tick thread still waits in os. The driver then drives one wait, as the tick thread's `sl_retrace_wait` would: the retraces due fire, a tick begins when one is past the current tick's last, and the tick boundary's work runs on the driver's thread, as in deterministic mode. A retrace needs no CPU hold, as the console's interrupt preempted whatever ran. The tick boundary's work does: it is game-side work (`sl_fs_dispatch` runs read callbacks there, and the render module's tick and the settings applied there belong to the game side), and the tick thread runs it holding its token. So when the step begins a tick, the driver holds the CPU (`sl_os_hold_begin`) around the tick hook alone, which waits for the running game threads to block, as the deterministic driver's hold does. The retrace's interrupt is delivered by os's service thread, as for any retrace raised from outside the game in normal mode (`deliver_interrupts`, `runtime_api.cpp`).
    4. If the step is not taken, wait as step 6e's driver does: `wait_steppable` while a thread drives or the runtime is paused, otherwise step 1 again.

    A tick thread outside os, such as a callback-mode loop or a test's host thread, is still never covered.
  - **What the tick thread sees:** `sl_tick_wait` and `sl_retrace_wait` never fail with `SL_ERROR_BUSY` because of the driver. While the driver's one-wait step runs, they wait for it to end (`idle_step_`, as in step 6e). The step ends at the deadline they would have waited for too. A retrace that falls while the tick thread runs outside os still waits for its next wait, as before.
  - **`sl_runtime_start` from a game thread.** Its caller owns the ticks from the start. That has always been the rule, and the port's attached main thread already relies on it. The contract now says so: the main thread in callback mode; in game-thread mode, the main thread or the game thread that runs the game's main, which leaves the main thread free to present. `sl_runtime_stop` stays the main thread's or the starter's.
  - **The port's threads.** The process's main thread starts the library, render, emu64's kit, fs and os, as today. Then, in place of `sl_os_thread_attach`, it creates and starts a game thread named `main` at priority 0, the attach's default. That thread starts the runtime, adds `stop_at_limit` (headless runs only), and calls `ac_boot_main`. `OSInit` binds it as the SDK's default thread (`dolphin_os.c:351`), whichever thread it is. Afterwards the main thread:
    - headless: joins `main` (`sl_os_thread_join` from outside the model), which never returns. The run ends with `_Exit` at play's first frame or at the tick limit, as in step 6j. So the deterministic run's line is unchanged.
    - `--window`: presents (below).
  - **`--window`:**
    - os and the runtime start in normal mode, without `start_calendar`: the host's own clock.
    - `sl_window_init(NULL)` comes before `sl_render_init`, on the main thread. The video driver is the environment's choice, else the platform's.
    - The render module starts on the GPU sink at 640x480, with `SL_RENDER_HASH_FRAMES` (and `SL_RENDER_CAPTURE_FRAMES` under `--diff`).
    - One window: title `Animal Crossing`, 1280x960, windowed, VSync.
    - Input: `sl_input_init(NULL)` after the window system, with the GameCube profile's default bindings. Keyboards and mice join port 0 and gamepads the first free port, as the window's pump reports them, so channel 0 is the keyboard until a gamepad arrives. The keys are input's defaults: WASD the stick, IJKL the C-stick, Space A, Left Shift B, E X, Q Y, R Z, Return Start, the arrows the pad's cross, 1 and 3 the triggers. Rebinding waits for the settings menus.
    - Sound: not started (found building this step). The first run with `ac_audio_init` on the device sink crashed within seconds of boot in the game's own sound engine, as step 6l (above) says; the same run without it reaches play and runs on. So `--window`, like the headless runs, never calls `ac_audio_init`, and step 6l starts it.
    - Each pass of the main loop runs `sl_window_pump` and `sl_input_update`, then ends the run if `sl_window_quit_requested` or the window's `close_requested` is set. Otherwise it calls `sl_window_frame_begin`, `sl_render_present(1.0f, NULL)` and `sl_window_present(window, 1.0f)`. Alpha 1 means interpolation is off and the latest submitted frame is shown; interpolation is step 9's.
    - The play line prints at play's first frame, and the run goes on: `ac_frame_end`'s `_Exit(0)` there (`emu64_glue.c`) applies to headless runs only.
    - The tick limit applies only when `--ticks` is given. Then the main loop ends the run once `sl_tick_count()` reaches it.
    - The run ends with `ac_port: window ticks <t> frames <n>` on stdout, the ticks begun and the images presented. Then `_Exit` with 0 if play's first frame was reached and 1 if not. Closing the window counts as reached, since the player chose to end it.
    - `--window` combines with `--validate` and `--diff` as they are.
  - **The build type.** A port build configured without `CMAKE_BUILD_TYPE` fails to link: GX's C99 `inline` `__GXReadCPCounterU32` (`include/dolphin/gx/GXRegs.h:18`) has no external definition at `-O0`. `port/CMakeLists.txt` defaults the build type to `RelWithDebInfo` when it is unset in a single-config generator, as the README's commands leave it.
  - **Platform libraries' allocations** (found building this step). The game's global `operator new` serves every C++ library in the process, not just the game, and the port's rule ([porting-model.md](porting-model.md), Statically linked modules) sends a game thread's allocations to the game's heap. On the GPU sink, the game thread's `sl_frame_submit` compiles pipelines through the GPU driver (`GpuSink::make_claimed`). A driver written in C++, such as lavapipe's LLVM, then allocates from JKR's heap until the heap runs out: `LLVM ERROR: out of memory` a few seconds after play's first frame. sonarlib now marks the calls that may reach platform code:
    - `sl_mem_host_scope_begin` and `sl_mem_host_scope_end` (`sonar/base/alloc.h`) open and close a scope on the calling thread, and the scopes nest. `sl_mem_host_scope` is nonzero inside one. A port's `operator new` sends what a thread asks for inside a scope to the host's allocator, as it does for a thread the game does not own.
    - Every call into the render module runs inside one, opened by the guard each call already takes (`Use`, `render_api.cpp`). The render module never calls back into the game. The other modules a game thread calls reach only C libraries, which allocate with `malloc`. A port's own glue can open a scope around platform code it calls.
    - The port's `game_new` (`JKRHeap.cpp`) asks `sl_mem_host_scope` before `sl_os_thread_current`.
- **Files:**
  - sonarlib:
    - `src/base/include/sonar/base/alloc.h`, `src/base/alloc.cpp`: the host scope; `src/core/render/render_api.cpp`: `Use` opens one;
    - `tests/unit/base/alloc_new_test.cpp`;
    - `src/core/os/cpu.hpp`, `src/core/os/cpu.cpp`, `src/core/os/thread.cpp`: `os::wait_tick_waiting` and `os::tick_thread_waiting`, and the notifies they need (below);
    - `src/core/runtime/runtime.hpp`, `src/core/runtime/runtime.cpp`: `Runtime::realtime_retrace`;
    - `src/core/runtime/runtime_api.cpp`: the driver in both modes;
    - `include/sonar/runtime.h`: the header comment ("The tick thread", "Retraces") and `sl_runtime_start`'s thread;
    - `tests/unit/core/runtime_os_test.cpp`;
    - the docs below.
  - The port (a branch from step 6j's):
    - `port/adapter/main.c`, `port/adapter/emu64_glue.c`, `port/adapter/ac_port.h`, `port/adapter/include/port/emu64_glue.h`;
    - `src/static/JSystem/JKernel/JKRHeap.cpp`: `game_new` asks for the host scope;
    - `port/CMakeLists.txt` (the build type, the window test), new `port/tests/window_test.cmake`;
    - `port/README.md` (`--window`, the keys), `port/NOTES.md` (The program: the threads and the window).
- **Internal interfaces** (C++, not public):
  - `bool os::tick_thread_waiting()`: under os's lock, true while os runs and the tick thread os keeps (step 6e) is a game thread in `Waiting` or suspended. `bool os::wait_tick_waiting(const std::atomic<bool>& stop)` blocks on `Cpu::idle_cv` until that holds (true) or stop is set or os is stopping (false). `handoff` (`cpu.cpp`) notifies `idle_cv` when the thread giving up the token is the tick thread and is not runnable, and `sl_os_thread_suspend` notifies it. With `set_tick_thread`'s notify (step 6e), every change it reads notifies, so it never polls.
  - `sl_result Runtime::realtime_retrace(const std::atomic<bool>& stop)` does steps 2 and 3 above with the host clock: `SL_OK` when it fired; `SL_ERROR_BUSY` when, at the deadline, a thread drives, or a hook, `tick_waiting` (os's `tick_thread_waiting`), says the tick thread no longer waits in os; `SL_ERROR_UNSUPPORTED` with the virtual clock or while paused; `SL_ERROR_NOT_INITIALIZED` when stopped or stop is set. Its sleep is the clock's `sleep_until`. Stopping waits out at most one retrace's sleep, as `Runtime::stop` waits for every thread inside the runtime.
  - `Runtime::Hooks` gains `tick_waiting`, set by `runtime_api.cpp` with os.
- **Behavior kept:**
  - Deterministic mode, step 6e's driver included, is unchanged: `runtime_os`'s cases keep their logs.
  - Normal mode without os, and normal mode with os while the tick thread drives or runs outside os, are unchanged.
  - The port's headless runs: `ac_port_play`'s line and `ac_port_diff`'s lines are step 6j's.
- **Leaves out:**
  - Input in headless runs: tests read no devices.
  - Sound, in every run: step 6l.
  - Saves (the memory card stays the glue's), rebinding, interpolation and resolution (step 9), and goldens (step 6n).
  - The window's letterboxing and resizing beyond what the GPU sink's presenter already does.
  - A retrace that falls while the tick thread runs outside os in normal mode still waits for its next wait.
- **Proof:**
  - A new case in **`base_alloc_new`** (unit), whose replaced `operator new` sees every allocation: `sl_mem_host_scope` is 0 outside a scope, nonzero inside one and inside a nested one, and 0 again after both end. Another thread sees 0 while the first is inside. An `sl_mem_host_scope_end` without a begin leaves it at 0.
  - New cases in **`runtime_os`** (unit), with os and the runtime in normal mode at 20 Hz ticks over NTSC retraces (3 per tick):
    - **The tick thread waits on a queue.** An attached main thread starts the runtime and waits on a queue. A created pad thread calls `sl_retrace_wait` 30 times and then sends to the queue. The receive returns within 2 s of real time. The pad thread's counts rise by at least 1 at each wait. A retrace callback logs each retrace's `sl_runtime_time_ns`, and each is at or after that retrace's deadline from the runtime's start. `sl_tick_count` rises by at least 9.
    - **The tick thread takes the ticks back.** After that receive, five `sl_tick_wait` calls from the main thread return `SL_OK` with tick indices one apart.
    - **A sleeping tick thread** (`sl_os_thread_sleep` for 10 retraces' worth of console ticks) returns within 2 s, and retraces fired meanwhile.
    - **A tick thread outside os.** The test's host thread starts the runtime without attaching, and a game thread waits in `sl_retrace_wait`. No retrace fires within 50 ms of real time, as today.
    - **Stop.** The attached tick thread waits on a queue nothing fills, while retraces fire. `sl_runtime_stop`, from the test's host thread, returns with the driver joined: `sl_retrace_count` then stays unchanged across 50 ms of real time.
  - **`ac_port_play`** and **`ac_port_diff`** (port): their lines are step 6j's, the three play runs one line, with hash `4b6269a823855fb9`.
  - **`ac_port_window`** (port, `window_test.cmake`): skipped without a disc, and without lavapipe's ICD, which SDL's `offscreen` driver needs for a Vulkan surface. With `SDL_VIDEO_DRIVER=offscreen`, `SDL_AUDIO_DRIVER=dummy` and `VK_DRIVER_FILES` set to lavapipe, so nothing opens on the desktop and nothing plays, it runs `ac_port --window --ticks 1800`. It requires exit 0, one play line, and a window line with `ticks` at least 1800 and `frames` above 0. The main loop checks the limit once a presented frame, so the run can begin a tick past it before the loop sees it. The builder reports both lines.
  - **Gates:** sonarlib's dev `check-tests`, ci-clang without warnings, clang-format clean. There is no asan-gpu run, as the GPU sink is unchanged. The existing `runtime_os`, `os_*`, `kit_vi` and `kit_dolphin_os` tests pass unchanged. On the port side: its build with no new warnings, its `ctest` on `orig/GAFE01_00`, and the matching build unchanged.
- **Docs:**
  - time-and-interpolation.md (The retrace clock): a normal-mode bullet beside step 6e's deterministic one.
  - platform.md (Deterministic mode), where step 6e's idle time is described: a sentence on normal mode, where the retrace keeps its wall time while the tick thread waits in `os`.
  - `include/sonar/runtime.h`: "The tick thread", "Retraces" and `sl_runtime_start`.
  - porting-model.md (Statically linked modules): the host scope in the `operator new` rule.
  - `port/README.md`, `port/NOTES.md` (also the `JKRHeap.cpp` edit).

#### Step 6l: the game's sound

- **Does:** every run starts the game's sound. Animal Crossing's music and sounds come from jaudio_NES's sequenced engine, the N64-style `Nas_*` engine, which mixes on the CPU (`rspsim.c`) into the frames the AI glue plays. That engine reads `audiorom.img`, which the package now holds, laid out by the importer for the host. `--window` plays the title's music and the game's sounds from then on, on the host's audio device. Headless runs mix on the null sink and print what they heard. The boot's jingle is JAudio1's, not this engine's, and stays off until step 6m.
- **Why:** step 6k's first run with sound crashed in this engine ([Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens), 6l). `audiorom.img` is not in the package, so `Jac_DVDOpen` fails, `__DoError` calls `ImageLoaded` (`dvdthread.c:166-174`), and the engine starts with no data. `Jac_CheckFile` then returns 0, so the DMA bounce buffer starts at `AUDIO_ARAM_TOP` (`dummyrom.c:80-91`), and the engine's DMAs write over where sequence 0 would be. A command in 0x60 to 0x67 then calls `MK_load(209)`, and `__Get_ArcHeader` returns NULL (`system.c:775`). The file alone is not enough: the engine reads its banks in place, as host structures, and its sequences and envelopes as the console's bytes.
- **Found, reading the engine and the disc** (`orig/GAFE01_00`):
  - `audiorom.img` is 8,300,384 bytes, three regions in a row, as the compiled tables (`game/audioheaders.c`) give them: sequences at 0 (0xCF700 bytes), banks at 0xCF700 (0x67C80) and waves at 0x137380 (0x6B33E0). The tables are in the executable, so they are host structures already: 249 sequences, 159 banks, 6 wave banks and 3 data entries. `Nas_InitAudio` points `AG.bank_header` and `AG.data_header` at them (`system.c:1240-1241`), and `Nas_BankHeaderInit` adds each region's base from the data table.
  - **A bank** starts with its drum table's offset, its sound effects' offset and one offset per instrument, which `Nas_BankOfsToAddr_Inner` (`system.c:811-912`) turns into pointers in place, stepping by `uaddr`: 8 bytes on the host. `__WaveTouch` (`system.c:1692`) does the same for each sample's `wavetable`, `loop` and `book`. A sample's data offset stays an offset into its wave bank. The structures a bank holds, console and host sizes: `smzwavetable` 0x10 and 0x20 (a 32-bit bitfield, then three pointers), `wtstr` 0x08 and 0x10 (a pointer and an `f32` tuning), `voicetable` 0x20 and 0x40, `perctable` 0x10 and 0x20, `percvoicetable` 0x08 and 0x10; `adpcmloop` (0x10, or 0x30 with a predictor state when its count is not 0), `adpcmbook` (8 bytes and 16 per predictor and order) and envelopes (pairs of `s16`) keep their sizes.
  - **Host sizes,** from a walk of every bank by the engine's own conditions, with structures 16-byte aligned and banks 32: the banks grow from 0x67C80 to 0x8F300 bytes, by 0x27680. The five permanent banks (0, 2, 153, 154, 155) take at most 0x6AA0 each, 0x18060 together (0x124C0 on the console); the 151 temporary ones at most 0x19C0, the three persistent ones (156 to 158) at most 0x5D20. No two structures overlap. The largest bank stays under `NA_RELOCATED_BASE` (0x10000 under `SONAR_PORT`). (First estimated at 0x865BC, 0x66A0, 0x1860 and 0x5960; the sizes here are the importer's, building this step.)
  - **Byte order on the run-time path.** Besides banks, the engine reads big-endian data natively in these places: the sequence map's `u16` offsets (`AudiomapHeaderStart`, a compiled byte array, read as `u16` at `system.c:349, 455, 467, 547` and `track.c:1291, 1399`), a sequence's own `u16` operands (`track.c:1557, 1563, 2028-2029`), and `melody.c`'s patch of a sequence's 19 `u16` offsets (`melody.c:643` and the loop after it, which adds to them in place). Envelopes come from banks, from sequences (`track.c:743, 1354`) and from `DEFAULT_ENV` (`audiotable.c:408`), and only `Nas_EnvInit` (`effect.c:281-306`) reads them. Sample data (VADPCM) is read a byte at a time. Filters that point into a sequence (`track.c:1542`) are written by `Nas_SetBPFilter` before they are read.
  - **Pools.** Permanent banks and sequences load into the engine's emem (`AGC.ememSize`, 0x28000): 0x1D3E0 on the console, 0x22F80 on the host. A persistent bank's cache is 0x4500 and the two temporary slots 0x2300 (`NA_SPEC_CONFIG`, `audioconst.c:23-26`), smaller than the host's largest. ARAM is `Jac_Start`'s 0x810000 (`game64.c_inc:1848-1852`): the console's file and the ARAM heap fit, the host's does not.
- **Settled here:**
  - **Sequences stay big-endian.** A sequence is a byte stream whose tables are found only by running it, so the importer cannot find its fields. The sequence region is copied as the disc's bytes, and each read above goes through `sl_load_be16` (`sonar/base/endian.h`), with `melody.c`'s add a load, the add and `sl_store_be16`. This is porting-model.md's exception to converting at import: data an interpreter walks is read in its own byte order where it is read.
  - **Envelopes stay big-endian** everywhere, since sequences hold them too: the importer copies a bank's envelopes as bytes, `DEFAULT_ENV` is written in the console's byte order under `SONAR_PORT`, and `Nas_EnvInit` reads each `s16` with `sl_load_be16`. Sample data stays as bytes. Loops and books come only from banks and are converted.
  - **The layout is `kits/jaudio`'s** (found building this step: it is the engine's, not the game's, so it belongs to the kit that already renders this engine's DSP). `sonar/jaudio/nas_rom.h` lays out a `Nas_*` engine's audio ROM for the host, from the ROM's bytes and the engine's data and bank tables as plain entries (an address, a size, a medium, a cache type and a bank's counts), with the limits the caller's build gives: `NA_RELOCATED_BASE`, each cache type's room and the most the banks may grow. It returns the host image and each table entry's new address and size. The kit declares the host structures as the engine declares them (`sl_jaudio_nas_wavetable` and the rest), so the host's compiler lays them out as it lays out the game's, and converts them itself, field by field; it fails, with the bank's number, offset and what it found, in the cases below. Its unit test lays out banks built in the test: every kind of structure, structures shared by several offsets, a loop with and without its predictor state, empty slots, and each failure. The port's importer turns the game's compiled tables into the kit's entries, checks each kit structure's size and field offsets against the game's own (`static_assert`), and writes the entries; `ac.schema` gains nothing for it.
  - **The importer** (importer `ac` version 2) writes two new entries from the disc's `audiorom.img`:
    - `audiorom.img`: the sequence region as the disc's bytes; then every bank, at a 32-byte boundary, laid out again for the host; then the wave region as the disc's bytes. A bank's head becomes `uaddr`-wide offsets. Its structures follow in the order of their console offsets, each at a 16-byte boundary and laid out once however many offsets name it, and each pointer field holds its target's new offset in the bank. Integers, `f32` tunings, loops and books are converted to host order by the kit, the `smzwavetable` bitfield through its declared fields. The walk follows `Nas_BankOfsToAddr_Inner`'s and `__WaveTouch`'s conditions: drum and sound-effect counts from the bank's table entry, empty slots left empty, a loop's predictor state only when its count is not 0. A structure that overlaps another, an offset outside its bank, or a field the walk does not know fails the import with the bank's number and offset.
    - `audiorom.tbl`, made by the port: the bank table's addresses and sizes and the data table's three entries as the host file has them, host-order `u32`s with a version word.
    - It fails if the banks grow by more than 0x40000, or if a bank is larger than its cache class allows (below).
  - **The tables at run time.** Under `SONAR_PORT`, `Nas_InitAudio` calls `ac_audio_rom_tables` (`port/adapter/dolphin_dvd.c`) before `Nas_BankHeaderInit`. It reads `audiorom.tbl` and writes each bank entry's `addr` and `size` into `AudiobankHeaderStart` and the data entries' into `AudiodataHeaderStart`. A package without it stops the run with a message: the package's importer version already refuses a version 1 package at mount.
  - **Pools at host sizes,** each a Portability edit:
    - ARAM: `Jac_Start` takes 0x40000 more (0x850000). The glue's ARAM is 16 MiB.
    - Bank caches: persistent 0x4500 to 0x6000, temporary 0x2300 to 0x3400 (two slots of 0x1A00).
    - The misc heap gets what the caches take, as `__Nas_MemoryReconfig` gives it what is left: jaudio's heap margin goes from 0x20000 to 0x22C00 in both places that size it (`neosthread.c:66-68`, `game64.c_inc:587`), so misc keeps step 6f's room.
    - Emem is unchanged, since the host's use fits.
    - The builder reports each pool's use at the window run's end. A load that fails for room is a gap.
  - **The program:**
    - Every run calls `ac_audio_init` after os starts and before the game's main, as `ac_port.h` says.
    - **Mix statistics are core audio's** (found building this step, for any port's proof as `sl_render_frame_hash` is for frames): `sl_audio_get_mix_stats` (`sonar/audio.h`) gives the output frames mixed since `sl_audio_init`, those with any sample at or above 1/256 of full scale (loud), and the `sl_hash` (XXH3, seed 0) of every output sample's float bits in order, for either sink, without a capture callback. Its unit test mixes a known voice on the null sink with manual pacing: the counts, a silent run's loud count of 0, and the same hash run after run.
    - Headless: the null sink, so the deterministic run's alarm pacing makes the mix the same run after run. The play line gains `audio <frames> loud <n> sound <hash>` from the mix statistics.
    - `--window`: the device sink, the driver the environment's choice, else the platform's. The window line gains `audio <frames> loud <n>`.
    - `AIInit`'s report that the game will not be heard then never prints; it stays for a glue run without audio.
    - A package the mount refuses for its importer version says to import the disc again, rather than the mount's error alone (found building this step: the error names only a version mismatch).
  - **Kept:** step 6f's boot sound edit (`game64_dummy.c_inc:203`) and the restart edit (`game64.c_inc:3573`), which does nothing once audio frames run.
- **Files:**
  - The port (a branch from step 6k's):
    - `port/importer/audio.cpp`, `audio.hpp` (new): the game's tables as the kit's entries, the layout checks and the two entries; `port/importer/import.cpp`: the entries and version 2;
    - `port/adapter/main.c`: `ac_audio_init`, the lines from the mix statistics, the importer version; `port/adapter/dolphin_dvd.c`, `port/adapter/ac_port.h`: `ac_audio_rom_tables`;
    - `src/static/jaudio_NES/internal/system.c`, `track.c`, `effect.c`, `audiotable.c`, `audioconst.c`, `neosthread.c`, `src/static/jaudio_NES/game/melody.c`, `game64.c_inc`: the edits above, each guarded;
    - `port/tests/play_test.cmake`, `port/tests/window_test.cmake`, the import test;
    - `port/README.md` (sound, re-importing), `port/NOTES.md`.
  - sonarlib:
    - `kits/jaudio/include/sonar/jaudio/nas_rom.h`, `kits/jaudio/src/nas_rom.cpp`, `kits/jaudio/tests/nas_rom_test.cpp` (new): the layout;
    - `include/sonar/audio.h`, `src/core/audio/`: the mix statistics, and their test;
    - the docs below.
- **Behavior kept:**
  - sonarlib's other tests, and its mix unchanged with or without the statistics.
  - The AI/DSP glue's tests (`ac_ai_dsp_port`, `ac_audio_port`) pass unchanged.
  - The decomp's matching build: every edit is guarded.
  - `ac_port_diff`: 0 different and 0 refused.
  - Every other package entry's bytes.
- **Leaves out:**
  - The boot jingle: step 6m.
  - The NES emulator's sound (`emusound.c`), which plays only in the NES games.
  - Code the run does not reach: the engine's loads of banks not yet in ARAM (`system.c:707-711`) and `__ExchangeWave` (`memory.c:1402`). A run that reaches them is a gap.
  - Audio in goldens (after step 6n) and a sound hash compared across compilers.
- **Proof:**
  - **The import test** (port): `audiorom.img` and `audiorom.tbl` imported twice are the same bytes. The sequence and wave regions equal the disc's. In every bank, each structure the walk lays out equals the disc's, read in the console's byte order field by field, with each pointer field naming the new offset of the structure the console's offset named. The table's sizes match the banks laid out.
  - **`ac_port_play`** (port): the three runs print one line, with `audio` above 0. Its counts and frame hash before `audio` are reported: they may differ from step 6k's, since sound's threads now take turns in os, and the builder says which changed. (Built: play's first frame comes at tick 557, not 712, so the ticks, GX bytes, DVD reads, frame hash, compiles and list holes changed; the instances and the other counts did not. `loud` is 0 there, as the title's music starts later. The port's NOTES.md has the line and the pools' use.)
  - **`ac_port_window`** (port): as step 6k's, on SDL's dummy audio driver, with `loud` above 0: by tick 1800 the title's music is playing.
  - **`ac_port_diff`**: 0 different and 0 refused.
  - **The kit's and the statistics' unit tests** (sonarlib), as above.
  - **Gates:** sonarlib's dev `check-tests`, ci-clang with 0 warnings and clang-format (no GPU code changes); the port's build with no new warnings, its `ctest` on `orig/GAFE01_00`, the matching build unchanged.
- **Docs:**
  - porting-model.md (Data): the exception for data an interpreter walks, and the jaudio pool row's new margin.
  - audio.md (Kits): Animal Crossing's sequenced music and sounds mix on the CPU through `Nas_*`; the DSP's JAudio1 channels play only the boot jingle; `kits/jaudio`'s audio ROM layout. audio.md: the mix statistics.
  - `port/README.md`: sound, and re-importing after this step. `port/NOTES.md`: the package's audio entries, the edits, and sound in the program.

#### Step 6m: the boot jingle

- **Does:** the jingle plays at the Nintendo logo. It is JAudio1's, the DSP-channel engine in `jaudio_NES/internal` (`Jaq_*`, `jammain_2.c`, `bankdrv.c`, `oneshot.c`), from a sequence, a bank (IBNK) and a wave set (WSYS) linked into the executable (`game64_dummy.c_inc`). The bank and the wave set are laid out for the host by sonarlib's `kits/jaudio`, which reads JAudio1's formats for any game that has them, when the port is built, as the system font is converted; the port registers them as the console does and its DSP glue renders the channels they start. `--window` plays the jingle at boot, and headless runs mix it on the null sink.
- **Why:** step 6f left the jingle off (`game64_dummy.c_inc:203`): `Bank_Test` (`bankread.c:27-106`) and `Wave_Test` (`waveread.c:37-118`) read the bank and the wave set in place as structures of 4-byte pointers and console-order integers, and turn each offset into a pointer with `PTconvert`. On the host each pointer is 8 bytes, so every structure that holds one moves its fields, and every integer and float is the other way round. Their formats are shared with other GameCube games (Pikmin, Luigi's Mansion, Super Mario Sunshine), so their layout is sonarlib's, not the port's ([Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens), 6m).
- **Found, reading the engine and the executable** (`orig/GAFE01_00`, the symbols in both revisions' `symbols.txt`):
  - **The data.** `NIN_SEQ` (0x60 bytes), `NIN_BANK` (0x880) and `NIN_WAVE` (0x240) are byte arrays in `game64_dummy.c_inc`, 32-byte aligned. `BootSound` (`game64_dummy.c_inc:198`) registers `NIN_WAVE` with `Wavegroup_Regist` and `NIN_BANK` with `Bank_Regist`, sets `dummy_callback` as the ARAM callback, and loads scene 0 (`WaveScene_Set`); the callback copies the samples, `nintendo_hi_0` (0x66A0 bytes of AFC, which the decompilation's build already extracts), into the heap `Jac_AllocHeap` gives it in ARAM. `DVDT_CheckPass` then calls `__OK`, which starts `NIN_SEQ` (`Jaq_SetSeqData`, `Jaq_StartSeq`). Nothing else in the game uses JAudio1's banks, wave sets or sequences.
  - **The sequence** is read a byte at a time (`__ByteRead` and the reads built on it assemble big-endian values), so it stays the console's bytes. The engine's only native reads of a sequence are `Cmd_FIRSet` (0xED) and `Cmd_EXTSet` (0xEE), which `NIN_SEQ` does not hold.
  - **The bank,** as `Bank_Test` walks it and the engine reads it (`bx.h`, invented names kept): `Ibnk_` ('IBNK', `_04` the file's size, `_08` the virtual bank number `Bank_Regist` reads, `_0C`, a pointer at 0x10 nothing relocates, then `Bank_` at 0x20: 'BANK' and 0xF0 slots). Slots 0x00 to 0x7F are instruments (`Inst_`: a flag, two `f32`, two oscillators `Osc_`, two `Rand_`, two `Sense_`, a count and that many `InstKeymap_`), 0x80 to 0xE3 voices (`Voice_`, whose contents `Bank_Test` relocates but nothing reads), 0xE4 to 0xEF percussion (`Perc_`: 'PER2', 0x84 bytes nothing reads, 128 `PercKeymap_`, an `s8` pan and a `u16` release per key). A keymap holds its velocity regions (`Vmap_`), as many as its count, each a velocity byte, at 4 a `u32` of the wave set's number and the wave's (`map[1]`, `oneshot.c:823, 875, 964`; `bx.h`'s two `s16` there are not what the code reads) and two `f32`. A percussion keymap's 0x08 and 0x0C are `Rand_` pointers (`EffecterInit_Perc`, `oneshot.c:144-149`). An oscillator's two vectors are `s16` triples read natively (`bankdrv.c:283-300`) up to one whose first value is 0xD (go to the triple its third value names), 0xE (hold) or 0xF (stop). `NIN_BANK` holds one percussion set (slot 0xE4) with keys 23 and 24, each with one velocity region, of waves 0 and 1; no instruments, voices, oscillators or random effects.
  - **The wave set,** as `Wave_Test` walks it: `Wsys_` ('WSYS', size, number, `_0C`, the archive table, the control group); `WaveArchiveBank_` ('WINF', a count, that many `WaveArchive_`); `WaveArchive_` (a 0x40-byte file name, a `jaheap_`, a load status, a count and that many `Wave_`); `Wave_` (format bytes, an `f32` rate, the sample's offset and length in its archive, loop fields, two `s16` history values, a pointer the engine sets, and at 0x28 a word nothing reads, as the archive places waves 0x2C apart); `CtrlGroup_` ('WBCT', the current scene, a count, that many `SCNE_`); `SCNE_` ('SCNE', a flag, a count, three `Ctrl_` pointers, that many `u32`); `Ctrl_` ('C-DF', 'C-EX' or 'C-ST', a count, that many `WaveID_`); `WaveID_` (an id, a `jaheap_`, a load status and a `Wave_` pointer the engine sets, -1 in the file). The `jaheap_`s are reset by `Wave_Test` (`Jac_InitHeap`). `NIN_WAVE` holds one archive, `nintendo_hi_0.aw`, of two waves, and one scene whose `C-DF` lists them; its `C-EX` and `C-ST` are empty. Its size field says 0x230.
  - **Host sizes:** `Ibnk_` 0x3E4 bytes to the end of its slots on the console, 0x7B0 on the host; `Perc_` 0x408 and 0x608; `PercKeymap_` 0x14 and 0x20 before its regions; `Osc_` 0x18 and 0x20; `WaveArchive_` 0x74 and 0x90 before its waves; `jaheap_` 0x2C and 0x48; `WaveID_` 0x38 and 0x60; `Wave_` 0x2C and 0x38. `Vmap_` (0x10), `Sense_` (0xC) and `Rand_` (0x10) keep theirs.
  - **Byte order and pointer width on the jingle's path,** besides the bank and the wave set:
    - `SOUNDID_` (`oneshot.h:30`) is a `u32` and its four bytes. `Jam_NoteOn` builds it as a value (`noteon.c:66-76`), and `Cmd_CheckWave` too (`jammain_2.c:2544`), and the one-shots read its bytes as bank, program, key and velocity (`oneshot.c:811-999, 1022-1034`), which on the host come in the other order. `oneshot.c:910` reads the value.
    - `Jam_SeqmainNote` reads a track's children at console offsets (`jammain_2.c:3202-3211`, `(u8*)track + 0x44 + 4 * i`) and its last key at 0xD5 (`jammain_2.c:2985`), which `seqp_` declares (`children`, `_D5`).
    - `EffecterInit_Perc` reads a percussion keymap's two `Rand_` pointers as `(int*)pmap + i + 2`, 4 bytes apart (`oneshot.c:145`).
    - `FORCE_RELEASE_TABLE` (`bankdrv.c:8`) is three `u32` that `Osc_Next` reads as six `s16` when a channel is forced to release (`bankdrv.c:251`), which on the host come in the other order.
    - `connect.c:177, 185, 192` compare a `WaveID_`'s `Wave_` pointer with `0xffffffff` through `saddr`, so on the host the file's -1 must be `0xffffffff` widened without its sign to match.
- **Settled here:**
  - **The layout is `kits/jaudio`'s** (`sonar/jaudio/jaudio1.h`, new): `sl_jaudio_ibnk_layout` and `sl_jaudio_wsys_layout` lay a JAudio1 bank and wave set out for the host, from the console's bytes, into the caller's buffer; with no buffer they give only the size. The kit declares the host structures as the engine declares them (`sl_jaudio_ibnk_*`, `sl_jaudio_wsys_*`, and `sl_jaudio_jaheap` for `jaheap_`), with each pointer field a `uintptr_t`, so the host's compiler lays them out as it lays out the game's, and converts them itself, field by field:
    - The walk is `Bank_Test`'s and `Wave_Test`'s, and the structures each reaches, by the engine's conditions: slots and pointers of 0 are empty; counts give the lengths of the arrays that follow them; an oscillator's vectors run to their 0xD, 0xE or 0xF triple; a `Ctrl_` is followed only in the slot its magic names.
    - The image holds those structures in the order of their console offsets, each at a multiple of 16 and once however many pointers name it. Each pointer field the engine relocates holds its target's offset in the image, which `PTconvert` turns into the pointer as on the console, since the image is linked at an address above its own size. A pointer field the engine does not relocate keeps the console's value, widened without its sign, so the file's -1 stays `0xffffffff` (`connect.c`).
    - Integers, floats and vectors are converted to host order; bytes, the file name and the fields nothing reads but whose types are unknown (`Perc_`'s 0x84 bytes, `Ibnk_`'s 0x14 to 0x1F, the three bytes after a `Vmap_`'s velocity) stay the console's bytes. A `Wave_`'s word at 0x28 is converted and kept after its declared fields. Every other field, the size fields included, holds the console's value.
    - It fails with `SL_ERROR_IO`, and the error text names the structure, its console offset and what it found, for: a wrong magic ('IBNK', 'BANK', 'PER2', 'WSYS', 'WINF', 'WBCT', 'SCNE'); a voice that is not empty, whose contents are unknown; a structure past the data's end, overlapping another, or reached as two kinds; a vector with no end triple, or a 0xD whose triple is past its end. A buffer smaller than the image is `SL_ERROR_INVALID_ARGUMENT`, and the buffer is left as it was. (Found building this step, each a file the engine could not read, also `SL_ERROR_IO`: a pointer of 0 the engine follows, such as a key map's velocity region; a count below 0; and a `Ctrl_` whose magic is not its slot's, 'C-DF', 'C-EX' or 'C-ST'.)
    - Its unit test lays out banks and wave sets built in the test: every kind of structure, structures shared by several pointers, empty slots and pointers, a looping vector, the unrelocated -1, and each failure, checking each field of the image against the input read in the console's order.
  - **The port** converts at build time, as the system font is (step 6f):
    - The decompilation's `config.yml`, both revisions, extracts `NIN_BANK` and `NIN_WAVE` as binaries (`assets/jaudio/NIN_BANK.bin`, `NIN_WAVE.bin`), which changes nothing it compiles. A build tree without them stops the port's configure with a message to build the decompilation again.
    - `ac-boot-sound <bank.bin> <wave.bin> <out.inc>` (`port/importer/boot_sound.cpp`, `boot_sound_main.cpp`, new) calls the kit and writes the two images as byte lists. It checks each kit structure's size and field offsets against the game's own (`static_assert`), `Vmap_` against the code's view (`testPercMap`, `oneshot.c:846`) and `Wave_`'s declared fields only. (Found building this step: the tool writes the two arrays' whole definitions, `u8 NIN_BANK[] ATTRIBUTE_ALIGN(32) = {…};` and `NIN_WAVE`'s, which `game64_dummy.c_inc` includes. `testPercMap` is local to `oneshot.c`, so the check is the code's view itself: `Vmap_`'s second word at 4, before `mVolume` at 8, the kit's `u32` there; `bx.h`'s two `s16` fall at 2 and 4.)
    - Under `SONAR_PORT`, `NIN_BANK` and `NIN_WAVE` in `game64_dummy.c_inc` are those bytes, 32-byte aligned, and `BootSound` registers them as on the console: step 6f's edit is removed. `NIN_SEQ` is unchanged.
  - **Portability edits** (each guarded):
    - `SOUNDID_` keeps the console's byte order: `noteon.c:76` and `jammain_2.c:2544` store the value with `sl_store_be32` into its bytes, and `oneshot.c:910` loads it with `sl_load_be32`.
    - `Jam_SeqmainNote` reads `track->children[i]` and `track->_D5` by name.
    - `EffecterInit_Perc` reads the keymap's `_08` and `_0C`.
    - `FORCE_RELEASE_TABLE` is the six `s16` the console reads ({0, 5, 0, 15, 0, 0}).
  - **The proof's line:** the DSP glue (`port/adapter/dolphin_dsp.c`) counts the audio frames in which the rendered channels hold any sample at or above 1/256 of full scale. The play and window lines gain `dsp <n>` after `loud`. Only the jingle uses the DSP's channels.
- **Files:**
  - The port (a branch from step 6l's):
    - `config/GAFE01_00/config.yml`, `config/GAFU01_00/config.yml`: the two extracts;
    - `port/importer/boot_sound.cpp`, `boot_sound.hpp`, `boot_sound_main.cpp` (new), `port/CMakeLists.txt`: the tool, its rule and the check for the extracts;
    - `src/static/jaudio_NES/game/game64_dummy.c_inc`, `src/static/jaudio_NES/internal/noteon.c`, `jammain_2.c`, `oneshot.c`, `bankdrv.c`: the edits above;
    - `port/adapter/dolphin_dsp.c`, `port/adapter/main.c`, `port/adapter/ac_port.h`: the `dsp` count and the lines (found building this step: the play line is printed by `port/adapter/emu64_glue.c`, which changes too);
    - `port/tests/play_test.cmake`, `port/tests/window_test.cmake`, and the boot sound test (new);
    - `port/README.md` (building the decompilation again), `port/NOTES.md`.
  - sonarlib:
    - `kits/jaudio/include/sonar/jaudio/jaudio1.h`, `kits/jaudio/src/jaudio1.cpp`, `kits/jaudio/tests/jaudio1_test.cpp` (new): the layout;
    - the docs below.
- **Behavior kept:**
  - sonarlib's other tests.
  - The AI/DSP glue's tests (`ac_ai_dsp_port`, `ac_audio_port`) and the import test pass unchanged; the package is unchanged.
  - The decomp's matching build: every edit is guarded, and the new extracts compile nothing.
  - `ac_port_diff`: 0 different and 0 refused.
- **Leaves out:**
  - JAudio1's voices (`Voice_`), which the kit refuses until a game's code reads them.
  - Laying out for a target other than the machine that builds: the tool's layout is its own compiler's, like `ac-font`'s byte order. Cross-building is a gap for the platforms that need it.
  - Code the jingle does not reach: instruments and oscillators from a bank, the sequence commands `NIN_SEQ` does not hold, and the engine's other loads. A run that reaches one with a host problem is a gap.
  - The jingle in goldens (step 6n) and a sound hash compared across compilers.
- **Proof:**
  - **The boot sound test** (port, new): the tool's output for `orig/GAFE01_00` is the same bytes run after run. Walked through the game's own structures (`bx.h`, `heapctrl.h`), each structure in the two images equals the extracted console bytes field by field, read in the console's byte order, with each relocated pointer naming the new offset of the structure the console's offset named, and each unrelocated pointer the console's value.
  - **`ac_port_play`** (port): the three runs print one line, with `dsp` above 0: the jingle sounded before play's first frame. Its other counts and hashes are reported, and the builder says which changed from step 6l's. (Built: `dsp` 355; `loud` went from 0 to 187636 and the sound hash changed; the ticks, GX bytes, DVD reads, frame hash and every other count are step 6l's. The bank grows from 0x880 to 0xE40 bytes and the wave set from 0x240 to 0x2A0. The port's NOTES.md has the line.)
  - **`ac_port_window`** (port): as step 6l's, with `dsp` above 0.
  - **`ac_port_diff`**: 0 different and 0 refused.
  - **The kit's unit test** (sonarlib), as above.
  - **Gates:** sonarlib's dev `check-tests`, ci-clang with 0 warnings and clang-format (no GPU code changes); the port's build with no new warnings, its `ctest` on `orig/GAFE01_00`, the matching build unchanged.
- **Docs:**
  - audio.md (Kits): JAudio1's bank and wave set layout in `kits/jaudio`, and that the jingle plays.
  - porting-model.md (Assets): data linked into the executable that the game reads in place is converted when the port is built, by a tool that calls sonarlib.
  - `port/README.md`: building the decompilation again after this step. `port/NOTES.md`: the boot sound, the edits and the `dsp` count.

#### Step 6n: the first port goldens

- **Does:** the port's first goldens. A test runs Dolphin on the player's disc with no input, dumping every frame and reading game variables as it goes, and runs the port with the same keys. It compares each scene's frame from the two sides, picked by the game's own state, not by its tick: the Nintendo logo fading in, held and fading out, and play's title demo. sonarlib gains `tools/capture` (`sl-capture`), which drives Dolphin and compares the frames; `sonar/goldens.h`, through which any port writes its frames for chosen keys; and the VI kit's pan. The port gains its capture run, the keys, and the portability edit that brings back the logo's fade.
- **Why:** goldens check the whole chain, game code, kits, loading and rendering, against the console as Dolphin plays it ([validation.md](validation.md), Port goldens), and merging (step 7) is proved by leaving them unchanged ([Steps 6b to 6n](#steps-6b-to-6n-from-packages-to-the-first-goldens), 6n).
- **Found by a prototype** (the port on the GPU sink, reading back after each submit; Dolphin 2609 with the settings below, its frame dumps and MemoryWatcher):
  - **The fade.** `JUtility::TColor::toUInt32` and `set(u32)` read and write the color as `*(u32*)&r` (`TColor.h`). On the console that word has `r` in its high byte; on the host, in its low one. `J2DGrafContext::fillBox` passes it to `GXColor1u32`, which the GX seam writes in the console's order, so the fader's black quad reached the GPU with alpha 0 and the logo never faded. With the color built in the console's order, the port fades the logo in over frames 2 to 32 and out over 32 frames, as Dolphin does. The same word reaches `JUTResFont` and the opacity tests in `J2DGrafContext` (`(u8)u32(mColorTL)`), which the same edit corrects. The frame hash at play's first frame changes (`ad41ee3261159765` to `3331f638d12a9e75`); no other count does.
  - **Dolphin's frames.** A frame dump is made when the VI starts a field on a frame buffer it has not shown (`SkipDuplicateXFBs`), and written at the next copy to the frame buffer, as `framedump_<n>.png` from 1. So dump `n` is the `n`th change of the frame buffer the VI shows, which MemoryWatcher reads at the SDK's shadow of the VI's top-field register (`802083DC`). MemoryWatcher sends a datagram at the end of every field, changed or not, so counting datagrams counts fields. The values it reads when the frame buffer changes to dump `n` are the game's two frames later: initial_menu's `frame_count` (`800E2698`) is `n + 2` at the change to every one of the logo's dumps. So the state a dump shows is the one read two frame-buffer changes earlier, as the game stood after that frame's tick.
  - **The logo, keyed by the fader's state** (`jc_fader`, `800E2608`, its `JUTFader`: `mStatus` at 4, `mTicksTarget` and `mTicksRun` at 8 and A): the fade-in's frames and the held logo are the same frame numbers on both sides, and Dolphin starts the fade-out 93 frames later than the port (it starts on `select_done`, a 5-second limit on the game's clock, and `load_game_done`, which waits for the disc). With Dolphin's copy filter off, every logo frame matches the port's at the same fader state: largest difference 31, at most 0.90% of pixels more than 8 apart and 0.35% more than 16, at the logo's edges (filtering) and in its gradient (dither under `JFWDisplay::preGX`'s RGBA6 with dither).
  - **The copy filter.** With Dolphin's copy filter on, the console's own (`DisableCopyFilter=False`), the held logo differs by up to 82 and 2.19% of pixels more than 8 apart: the display copy's vertical filter (`GXSetCopyFilter`, rows 16, 32, 16 of 64 in `customized_GXNtsc480IntDf`), which the port's display does not apply. The GX front end leaves a copy to the frame buffer to the recorder (step 6h), so the port draws the EFB as it is.
  - **The gray first frame.** The port's frame 1 is GXInit's copy clear, 64 gray, under the fader at alpha 247. On the console no copy reaches the frame buffer on frame 1 (`JUTXfb`'s indices are -1), so frame 1 is never displayed, and Dolphin's first dump is frame 2.
  - **Play.** `game_class_p->exec` becomes `play_main` 451 frame-buffer changes after boot in Dolphin. Play's first frames are black on both sides and the town fades in from play's 20th frame. From `VIConfigurePan(20, 6, 598, 464)` on (`jsyswrap.cpp:244`), Dolphin's dumps are 608 x 464, the words the VI fetches: from the frame buffer's column 16 and row 6. The port renders and reads back the whole 640 x 480 EFB.
  - **Play's random state.** Everything random in the title demo, the player's look and the falling petals among it, comes from `qrand`, whose one seed is `osGetCount()` at `init_rnd` (`sys_math.c:6-8`, from `second_game_init`). Dolphin's tick there includes the time its disc reads take, so its seed differs from the port's. MemoryWatcher reads the seed as `__qrand_idum`'s first change (`80217DE8`). With the port given Dolphin's seed, the player and the petals at play's 60th frame match Dolphin's.
  - **The NPCs.** The NPC control gives an NPC's actor one of nine buffers of `0x9D0` bytes (`aNPC_actor_class_overlay_c`, `ac_npc_ctrl.c_inc:697`) and refuses a class larger than that (`:647`). At the host's sizes, where the classes' pointers are 8 bytes, the 81 NPC classes are `0xB68` to `0xBE8` (Porter's, `0x9AC` on the console, is `0xB88`), so `Actor_malloc_actor_class` failed and every NPC made through it was never created: Porter at the station in the title demo, and one more. With buffers of `0xC00`, both are made and drawn, and the first play frame's hash does not change (Porter is hidden on it). The buffers are the executable's, outside main memory, so the play line's `unowned` goes from 5 to 6; drawing is unchanged.
  - **Play against Dolphin,** with the seed and the NPCs: play's frame `n` is Dolphin's dump `450 + n`, and at frames 20, 40, 60 and 80 at most 0.44% of pixels differ by more than 16, at edges (filtering) and in the falling petals' blending.
  - **The lag after the fade-in** (found by the port's first goldens run against the prototype's dumps, with `--lag 2`): the fade-in's frames match Dolphin's dumps at the same keys, but from the fade-out on a port frame matches the dump whose keys are two frames less, `fader_time`'s run or `game_frame`. At play's 40th to 80th frames the dump at the same keys differs in 1.7% to 8.9% of pixels and the one two frames less in at most 0.44%; the fade-out's frames are closest there too (0.05% at its 8th frame, 0.23% at the same keys). Dolphin's frame buffer changes as often in both (one change a datagram), so Dolphin shows a frame two changes sooner after its keys once the game loads beside its frames; no key read at the frame-buffer change tells the two apart. Dolphin's `game_frame` also skips from 1 to 3 at play's start (a frame it never shows). Adjacent fade steps differ by less than the threshold, so a fade scene catches an error of two steps or more, not one.
  - **Play's first frames** are black up to the 10th and at most 16 from black at the 20th: within the threshold whatever they show.
- **Settled here:**
  - **`tools/capture`** (`sl-capture`, new; on POSIX hosts, as Dolphin's MemoryWatcher is a Unix datagram socket; with SDL3, for PNG), two commands, each generic, with the keys and addresses the port gives:
    - **Scenes.** A scenes file names the frames compared, one scene a line: `<name> <key>=<hex> …`, `#` to the line's end a comment. A scene is the first frame whose keys hold every value its line gives; `ref:<key>=<hex>` applies to the reference only, `port:<key>=<hex>` to the port only. A key a frame does not have matches nothing. The same file drives both sides.
    - **`sl-capture dolphin`** `--dolphin <exe> --boot <file> --scenes <file> --out <dir> --frame <location> --lag <n> --watch <name>=<location>[-<location>] … [--set <System.Section.Key>=<value> …] [--game-ini <id> <Section.Key>=<value> …] [--check-counter <name>] [--timeout <s>]`. It makes `<out>/user`, a new user directory (it refuses an `<out>` that exists and is not empty), with `MemoryWatcher/Locations.txt` holding every location, and `GameSettings/<id>.ini` the game settings given, which outrank the command line's. It binds the datagram socket at `MemoryWatcher/MemoryWatcher` before starting Dolphin as `<exe> -u <out>/user -p headless -v Vulkan -C <setting>=<value> … -e <boot>`, with the settings below and then the `--set`s. A location is MemoryWatcher's (`<hex address> [<hex offset> …]`, a pointer chain); `<a>-<b>` is the difference of two, as a u32. Each datagram is a field; each change of `--frame`'s value is the next dump. Frame `n`'s keys are the watched values as they stood at frame `n - lag`'s change; the first `lag` frames have none, and match no scene. Once every scene has a frame and the frame buffer has changed once more, it sends Dolphin one SIGINT, which writes the last dump, and waits for it to exit; past `--timeout` (default 300 s) it kills Dolphin and fails. It writes:
      - `<out>/frames.tsv`: a header, `frame field` and the watch names, then one line a dump, values in hex, `-` for each value of the first `lag` frames;
      - `<out>/watch.tsv`: every change MemoryWatcher sent of a watched name, `<field> <name> <hex>`, in order;
      - `<out>/<scene>.png`: each scene's dump, copied from `user/Dump/Frames`;
      - `<out>/done`, last.
      It fails, naming what, for: a scene with no frame, a dump missing, Dolphin exiting first or not starting, and with `--check-counter`, a frame from the first with keys, up to the first where the named key does not grow by 1, whose key is not its frame number (which proves the lag).
    - **`sl-capture compare`** `--reference <dir> --port <dir> --scenes <file> [--threshold <n>] [--share <fraction>]`: for each scene, the reference's `<scene>.png` against the port's `<scene>.ppm`, each pixel by its largest channel difference in RGB, failing when more than `share` (default 0.01) of pixels differ by more than `threshold` (default 16). The port's frame is what the VI shows (`sonar/goldens.h`); a reference larger than it is Dolphin's raw frame-buffer dump, the whole words the VI fetches, and is compared from column `x mod 16` of the shown rectangle the port's `scenes.tsv` gives, at the port's size; other sizes fail. One line a scene, `sl-capture: scene <name> port <frame> reference <frame> largest <n> differing <share>`, a picture of the difference, red where pixels differ, as `<port dir>/<scene>_diff.png` when it fails, and a last line `sl-capture: scenes <n> passed <n> failed <n>`. Exit 1 on any failure.
    - **The cache.** `sl-capture dolphin --cache <dir>` writes into `<dir>/<key>`, the key the SHA-1 of Dolphin's `--version` output, every file under the boot file's disc directory (the directory above `sys/`, by relative path and content, in path order), the scenes file and the command line; when `<dir>/<key>/done` exists it does nothing; otherwise it removes what an unfinished run left there and captures. Either way it prints the directory, its output's last line. `--cache` and `--out` are exclusive. The socket's path must fit a Unix socket's (107 bytes); a longer one fails, naming it, so a cache in a deep build tree is given relative to the working directory. Nothing in a cache is committed.
    - **Dolphin's settings,** set by `sl-capture` on every run, so a run is the console's as Dolphin plays it, at 1x with enhancements off: no audio output; the custom clock on at the port's start, 2001-12-14 12:00:00 (`CustomRTCValue=1008331200`); no controller in port 1, no memory cards; single core, FPRF and accurate NaNs; frame dumps silent, as images, at the frame buffer's own size (`FrameDumpsResolutionType=2`); internal resolution 1, MSAA 1, no SSAA; true color off, the copy filter off, no mipmap detection, anisotropy and texture filtering at the game's; exact depth, EFB and XFB copies to RAM and not deferred, format changes emulated, EFB access and the bounding box on, accurate texture sampling. The port's test adds the game's safe texture cache at 0 samples for `GAFE01` (`GameSettings`: the game's own INI sets 512).
    - Its unit test, `tools_capture`, runs `sl-capture dolphin` on a stand-in Dolphin built by the test, which sends a script's datagrams to the socket and writes a script's PNGs, and checks the frames' keys and lag, differences of locations, scenes on each side, `--check-counter`, SIGINT and the timeout, each failure, and the cache; and `sl-capture compare` on images it writes: equal, at the threshold and the share and past them, the crop, and sizes that fail.
  - **`sonar/goldens.h`** (core, new): a port's capture of the frames its scenes name, on the GPU sink with no window.
    - `sl_goldens_open(const char* scenes, const char* out_dir)`, on the main thread after `sl_render_init`: reads the scenes file as `sl-capture` does (the `port:` keys and the shared ones). `SL_ERROR_UNSUPPORTED` on the null sink, `SL_ERROR_IO` for a file it cannot read or a line it cannot parse, naming the line.
    - `sl_goldens_frame(const sl_golden_key* keys, uint32_t count, const sl_golden_rect* shown)`, on the game thread after each `sl_frame_submit` and before the next, for the frame submitted last, with its keys as the port reads them then: appends the frame's number (from 1) and keys to `<out>/frames.tsv`. When the frame is the first that matches a scene still to capture, it waits while the main thread presents that frame at alpha 1, reads back the main target and writes the `shown` rectangle of it (the part of the frame buffer the VI shows, in the main target's pixels) as `<out>/<scene>.ppm` (binary PPM, RGB), and a line of `<out>/scenes.tsv` (`<scene> <frame> <x> <y> <width> <height>`). A key is a name and a u32, as the console reads it.
    - `sl_goldens_serve()`, on the main thread: does the captures `sl_goldens_frame` asks for, and returns `SL_OK` once every scene is written, or `SL_ERROR_NOT_FOUND` after `sl_goldens_stop()` (any thread) with scenes left, which it names in the log. `sl_goldens_close()` ends it.
    - Its test, `gpu_goldens` (GPU tier), draws frames whose keys it sets on a game thread of its own and checks which frames are written, their pixels against `sl_render_read_pixels` of the same frame and the crop, `frames.tsv` and `scenes.tsv`, a scene never matched, and each error.
  - **The VI kit's pan** (`sonar/vi/vi.h`): `sl_vi_configure_pan(x, y, width, height)` and `sl_vi_get_pan`, the rectangle of the frame buffer the VI shows, as `VIConfigurePan` sets it; `sl_vi_get_pan` gives `SL_ERROR_NOT_FOUND` before the first. The port's `VIConfigure` sets it to the whole frame buffer (`fbWidth`, `xfbHeight`) and `VIConfigurePan` to its arguments, as the SDK's do (`dolphin/vi/vi.c`). The kit's test checks both.
  - **The tolerance:** a pixel differs when its largest RGB channel difference is more than 16; a scene fails when more than 1% of its pixels differ. Measured on the logo: 0.35% at most; a fade missing a frame's step, 4.7%.
  - **The fade and the gray first frame:** the fade is the console's, after the `TColor` edit, and every scene of it is compared. Frame 1 is not a scene: the console never shows it.
  - **What the frame hash may depend on:** the frame hash checks one build on one machine from run to run; goldens are pixels, never hashes. It may depend on the layout of the game's heaps in its arena, since owners are offsets in it (step 6g), so a change in what the port takes from the arena changes it, as step 6j's did; it may not depend on where the host places the arena or the executable. One place did: `ProgramCache::mark_written` deletes the programs a write drops in its hash map's order, which comes from their lists' host addresses, and the freed model and mesh handles are reused first in, first out, so later handles' ids, which the hash holds, followed the host's addresses. It now deletes them in the order they were compiled (a serial in `Program`). `drop_all`, for the cache's end and for running out of memory, keeps its order. `kit_emu64`'s compile test checks the order: two programs a write drops, compiled in the order their keys' hash map does not keep, give their handles to the next two compiles in compile order.
  - **The virtual display** is the GPU sink's main target read with `sl_render_read_pixels`, which needs no window and shows no post chain, layer or overlay; `SL_WINDOW_VIRTUAL` is for a window's own output and goldens do not use it ([validation.md](validation.md), Port goldens, as built).
  - **The port:**
    - **The `TColor` edit** (`include/JSystem/JUtility/TColor.h`, guarded): `toUInt32` builds `r << 24 | g << 16 | b << 8 | a` and `set(u32)` takes the bytes from the same places.
    - **The keys,** read natively, as Dolphin reads them at the decomp's symbols: `menu_frame`, initial_menu's `frame_count` (`initial_menu.c:244`, through an accessor in the file under `SONAR_PORT`; `800E2698`); `fader` and `fader_time`, `jc_fader`'s `mStatus` and `mTicksTarget << 16 | mTicksRun` (an accessor in `jsyswrap.cpp`; `800E2608` with offsets 4 and 8), 0 while there is none; `game_frame`, `game_class_p->frame_counter` (`800030C8 10 30 98A24 A0`: the OS module list's first module, foresta.rel, its section table, `.bss` at `98A24` from it, `game_class_p`); and `play`, 1 while `game_class_p->exec` is `play_main`, else 0, which the reference reads as `exec` less foresta's text section's entry (`800030C8 10 30 98A24 4` less `800030C8 10 8`), `play_main`'s offset in the text from `symbols.txt` plus the entry's executable bit: `2bb0c7`.
    - **The NPCs' buffers** (`src/actor/npc/ac_npc_ctrl.c_inc`, guarded): `0xC00` bytes, for the size test and the buffers alike, through `aNPC_ACTOR_CLASS_SIZE`.
    - **The seed:** `--qrand-seed <hex>` makes `init_rnd` seed `qrand` with that value (`sys_math.c`, guarded, through `ac_port_rnd_seed`), the reference's first value of `__qrand_idum` after its start (`watch.tsv`).
    - **`ac_port --package <file> --goldens <scenes> <dir> [--qrand-seed <hex>]`:** headless and deterministic, as every run without `--window`, on the GPU sink at 640 x 480 with no window, through SDL's offscreen video driver and lavapipe in the test. The GX glue's frame begin calls `sl_goldens_frame` for the frame submitted before it, with `sl_vi_get_pan`'s rectangle and the keys as they stand then, after that frame's tick, where Dolphin reads them (initial_menu counts its frame after `JW_EndFrame`, the game before its draw); play's first frame ends no run; the main thread serves the captures, prints `ac_port: goldens scenes <n> frames <n>` and exits 0 once every scene is written; `--ticks`'s limit stops the captures and exits 1. Without `--goldens` nothing changes.
    - **The scenes** (`port/tests/goldens.scenes`): `logo_in_03`, `_08`, `_16`, `_24` and `_31`, the fade-in's frames (`fader=2`, `fader_time=0x200000` and the run; the first two frames have no keys in the reference); `logo_held`, `menu_frame=100` with `fader=1`; `logo_out_02`, `_08`, `_16`, `_24` and `_31`, the fade-out's (`fader=3`); `play_40`, `_50`, `_60`, `_70` and `_80`, play's frames (`play=1`, `game_frame` the frame), run with the reference's seed. From the fade-out on, the reference's `fader_time` run and `game_frame` are the port's less 2 (`ref:` and `port:`), the lag after the fade-in above.
    - **`ac_port_goldens`** (port, new, `port/tests/goldens_test.cmake`): with the disc and `AC_DOLPHIN` (a cache variable, the `dolphin-emu-nogui` of upstream's tag 2609), it runs `sl-capture dolphin` into the build tree's cache, given relative to the test's directory, with the keys' locations, `--lag 2` and `--check-counter menu_frame`, takes the seed from `watch.tsv`, runs `ac_port --goldens` on the package `ac-import` writes, and runs `sl-capture compare`, printing every line. Skipped without the disc, Dolphin or lavapipe.
- **Files:**
  - sonarlib:
    - `tools/capture/main.cpp`, `capture.cpp`, `capture.hpp` (new), `tools/CMakeLists.txt`;
    - `include/sonar/goldens.h`, `src/core/goldens.cpp` (new), the core's CMake;
    - `kits/vi/include/sonar/vi/vi.h`, `kits/vi/src/vi.cpp`, the kit's test;
    - `kits/emu64/src/compile.hpp`, `compile.cpp`, `kits/emu64/tests/compile_test.cpp`: the drops' order;
    - `tests/unit/tools/capture_test.cpp`, the stand-in Dolphin, `tests/gpu/goldens_test.cpp` (new), `tests/CMakeLists.txt`;
    - the docs below.
  - The port (a branch from step 6m's):
    - `include/JSystem/JUtility/TColor.h`, `src/actor/npc/ac_npc_ctrl.c_inc`, `src/static/initial_menu.c`, `src/static/jsyswrap.cpp`, `src/system/sys_math.c`: the edits above;
    - `port/adapter/main.c`, `emu64_glue.c`, `dolphin_gx.c`, `dolphin_vi.c`, `ac_port.h`, `port/adapter/include/port/goldens.h` (new): `--goldens`, `--qrand-seed`, the keys and the pan;
    - `port/tests/goldens.scenes`, `port/tests/goldens_test.cmake` (new), `port/CMakeLists.txt`;
    - `port/README.md` (Dolphin for the goldens), `port/NOTES.md`.
- **Behavior kept:**
  - sonarlib's other tests and goldens.
  - `ac_port_play`: the three runs print one line, whose frame hash is `3331f638d12a9e75` after the `TColor` edit (and the drops' order, if it changes it, the builder says); `unowned` is 6 (the NPCs' buffers); every other count is step 6m's. `ac_port_diff`: 0 different and 0 refused. `ac_port_window` as step 6m's.
  - The decomp's matching build: every edit is guarded.
- **Leaves out:**
  - The display copy's vertical filter and the VI's horizontal scaling of the pan's width to the display: what the console's display does to the EFB is the presenter's (step 9), and Dolphin runs with its copy filter off until then.
  - Input replays and movies, and goldens past the title demo.
  - Audio in goldens.
  - Play's frames past the 80th: not measured, and the title demo's later frames may depend on when its loads finish, which no key holds yet.
  - Why Dolphin's lag changes after the fade-in, and a key that follows it: the scenes give the measured difference instead.
  - A display copy whose frame buffer is not the EFB's size (`xfbHeight` other than `efbHeight`): its shown rectangle would need the copy's scale. A gap for the game that does it.
  - Windows: `sl-capture` needs MemoryWatcher's socket.
- **Proof:**
  - **`ac_port_goldens`** (port): every scene passes, its lines reported.
  - **`ac_port_play`, `ac_port_diff`, `ac_port_window`** as kept above, and the port's other tests.
  - **sonarlib's tests:** `tools_capture`, `gpu_goldens`, the VI kit's and `kit_emu64`'s.
  - **Gates:** sonarlib's dev `check-tests`, `gpu` (the core gains GPU-tier code), ci-clang with 0 warnings and clang-format; the port's build with no new warnings and its `ctest` on `orig/GAFE01_00` with Dolphin, the matching build unchanged.
- **Docs:**
  - validation.md: Port goldens as built (the scenes, keys, tolerance, Dolphin's settings, the cache, what the hash may depend on), and Captures (`tools/capture` as built).
  - porting-model.md: a port's goldens through `sonar/goldens.h` and `sl-capture`.
  - `port/README.md`: building Dolphin 2609 and `AC_DOLPHIN`. `port/NOTES.md`: the capture run, the keys, the edits.

#### Steps 7a to 7h: merging in core

Step 7 was one row, "merging in core: shared mesh buffers, per-draw values in storage buffers, indirect draws", proved by `sl_render_stats` showing fewer batches and bindings and by the town replay measured against the GX front end drawing the original emu64. `sl_render_stats` counts no batches or bindings, and nothing measures the port's run, so neither the savings nor the comparison could be shown. The step is eight, in this order, each specified in a document change of its own before it starts: the counts, the port's measured run and its reference, two of the three parts of merging ([rendering.md](rendering.md), Retained models, Merging), two steps that the runs after the second part called for, then the third part, and a step the runs after it called for, each proved against the steps before it. The runs after 7d found the kit's preparation slowed by presents queued on the GPU without a bound, and nearly all of a present's GPU time in the combiner's fragment shader, so the GPU's time is measured (7e) and that shader made cheaper (7f) before indirect draws (7g), which are measured with them. The runs after 7g found the kit's longest ticks in the game thread's copies of new textures and meshes, each submitted on its own, so they move into the present's command buffer (7h).

A prototype counted what the GPU sink encodes at each present of the port's title demo in play, headless on lavapipe, with the port's draws as step 6n leaves them. A present encodes 172 draws on average (87 to 199) in 172 draw calls, over 8.4 views: 19 pipeline bindings, 96 vertex and 81 index buffer bindings, 114 texture bindings, 5.7 storage buffer bindings, and 513 uniform pushes (426 vertex, 87 fragment). 157 of the draws are skinned, 168 lit and all combiner draws; none takes two passes or blends. The mesh changes 89 times a present and its stride about once, so shared buffers per stride (7c) would remove about 95% of the buffer bindings. The vertex pushes are per draw, which storage buffers (7d) remove. 52 draws a present (17 to 71, the longest run 44) have the same pipeline and textures as the draw before them, so indirect draws (7g) would take the calls from 172 to about 120. The texture bindings are what is left, and texture arrays stay a later option ([rendering.md](rendering.md), Merging). The 2D layer's views draw nothing in play; the title's and the logo's frames draw 1 or 2.

**7a: draw counts in `sl_render_stats`,** specified in full in [Step 7a](#step-7a-draw-counts-in-sl_render_stats) below.

**7b: the port's measured run.** The roadmap's town replay needs input replays, which no step has made; until one does, the run is the title demo's town, which needs no input. The GX front end drawing the original emu64 runs today only as `--diff`'s second capture; this step gives it a run of its own that draws every frame, in the same build as the kit's. Specified in full in [Step 7b](#step-7b-the-ports-measured-run) below.

**7c: shared mesh buffers,** specified in full in [Step 7c](#step-7c-shared-mesh-buffers) below. **7d: per-draw values in storage buffers,** specified in full in [Step 7d](#step-7d-per-draw-values-in-storage-buffers) below. **7e: presents in flight and GPU time,** specified in full in [Step 7e](#step-7e-presents-in-flight-and-gpu-time) below. **7f: the combiner's GPU cost,** specified in full in [Step 7f](#step-7f-the-combiners-gpu-cost) below. **7g: indirect draws,** specified in full in [Step 7g](#step-7g-indirect-draws) below. **7h: uploads in the present's command buffer,** specified in full in [Step 7h](#step-7h-uploads-in-the-presents-command-buffer) below. Each is measured against the step before it and against 7b's reference run.

- **Decided (2026-11-07):**
  - Neighbors in recorded order merge too. The Vulkan specification's primitive order makes the draws of one indirect call, and the instances of each, run in the call's order, so draws whose order matters keep it in one call. SDL_GPU on Vulkan without `multiDrawIndirect` issues the call's draws one by one, in order. Metal draws them one by one; D3D12's order is for 7g's spec to show. With this, step 7 gives the port, whose draws are all in order, what it measures, and [rendering.md](rendering.md)'s Merging says so in 7g's change.
  - Marking emu64's draws order-independent (D32) is not part of step 7: the order of draws at equal depth changes pixels, and the goldens and the differential test hold today's.
  - "Batches" in the proofs are draw calls (`draw_calls`), as the GPU sink encodes them.
  - SDL_GPU is the only backend measured: the draw's index reaches the shaders by an instance-rate attribute from `firstInstance`, which SDL_GPU's Vulkan backend asks for by default; shared buffers are one per stride and index size, their ranges reused after the frames that read them complete. The `gl` backend, not built yet, is left out.

#### Step 7a: draw counts in `sl_render_stats`

- **Does:** `sl_render_stats` counts what the GPU sink encodes for a frame's draws at each present: the draws, the draw commands, and the pipeline, buffer, texture and storage buffer bindings and uniform pushes that draw them.
- **Why:** merging's steps are proved by these counts falling while every hash and pixel stays ([validation.md](validation.md), Port goldens, Retained models), and 7b reads them for the port's baseline. Today `sl_render_stats` counts no batches or bindings.
- **Found by a prototype** (the counters below added to the GPU sink, printed by the port and by `gpu_render_budget`; never committed): the port's counts above ([Steps 7a to 7h](#steps-7a-to-7h-merging-in-core)), which 7b measures again with the counters as built. The counting only tallies what `draw_view` encodes, so no frame's hash or pixels can change with it.
- **Settled here:**
  - **`sl_render_stats`** gains, after `models`:
    ```c
    /* What the GPU sink encoded for the frames' draws, at every present: the main target's views at each
       sl_render_present, the 2D layer's at each window present that draws it. Not clears, copies, the post chain or
       the overlay. 0 on the null sink. */
    uint64_t draws;          /* draws drawn, each once however many passes or calls draw it */
    uint64_t draw_calls;     /* draw commands, each pass of each */
    uint64_t pipeline_binds;
    uint64_t buffer_binds;   /* vertex and index buffer bindings, each call once */
    uint64_t texture_binds;  /* texture and sampler bindings, each call once */
    uint64_t storage_binds;  /* storage buffer bindings, each call once */
    uint64_t uniform_pushes;
    ```
    Like the other counters, they count since `sl_render_init` and are zeroed while stopped.
  - **What each counts,** in `GpuSink::draw_view`, which encodes every view's draws, the main target's and the 2D layer's. Only the calls made in its own body, its `draw_instances` and `draw_range`, and `push_generate` count; none made in `draw_clear` or `run_copy`, wherever they are called from:
    - `draws`: the instances `draw_instances` draws, the sum of its `n`; a particle draw is one.
    - `draw_calls`: each `draw` or `draw_indexed` in `draw_range`, so a two-pass draw counts two and a batch past a push's instances one a push.
    - `pipeline_binds`: each `bind_pipeline` in `draw_view`, including a second pass's; not `draw_clear`'s.
    - `buffer_binds`: each `bind_vertex_buffers` and each `bind_index_buffer`, a particle draw's included.
    - `texture_binds`: each `bind_samplers` in `draw_view`.
    - `storage_binds`: each `bind_storage_buffers` in `draw_view`.
    - `uniform_pushes`: each `push_uniforms` in `draw_view` and `push_generate`: fragment, generators, the frame meshes' blend, particles, vertices and lights. `push_generate` returns whether it pushed, and `draw_view` counts it. A view's first combiner batch always pushes its generate block, a material without generators included, since nothing was pushed to its slot yet; `push_generate`'s comment, which says otherwise, is corrected.
    - Nothing else the sink encodes counts: view clears, copies and render-target resolves, the post chain, the letterbox, upscaling and the overlay.
  - **Where they live:** atomics in the GPU sink, which each `draw_view` adds its own tallies to once, at its end, relaxed; `GpuSink::stats` loads them into `sl_render_stats`, as it does `pipelines`. The null sink leaves them 0.
- **Files:** `include/sonar/render.h`; `src/core/render/gpu_sink.cpp`; `tests/gpu/render_test.cpp` (the case below, named in the file's header comment), `tests/gpu/window_test.cpp`, `tests/unit/core/render_test.cpp`, `tests/synthetic/render_budget_test.cpp`; the docs below.
- **Behavior kept:** every frame hash, pixel, readback and golden; every other counter. The port: `ac_port_play`'s line, `ac_port_diff`, `ac_port_goldens` and the port's other tests unchanged.
- **Leaves out:**
  - The overlay's Statistics page showing the counts: ImGui's text lines never reach the item hook the UI tests read (`ItemAdd` calls it only for an item with an id), so no test could check it. A later change with a test of its own.
  - Counts per view, and the encoding the counts leave out (above).
  - Times, and the port reading the counts: 7b.
  - Merging: 7c, 7d and 7g.
- **Proof:**
  - **`gpu_render`**, a new case, "gpu render: draw counts in sl_render_stats": the 64 x 64 target, one view unless given, draws in recorded order unless given; pooled meshes (`sl_mesh_create`), quads of positions only and not indexed unless given, (f)'s adding one joint index a vertex; an opaque material with no combiner unless given; draws with no transforms, but a skinned draw's one, for its mesh's one joint; textures RGBA8 with the default sampler. Each count is the difference around one `sl_render_present` of the frame (the sink makes a frame's pipelines at its submit). Worked by hand from `draw_view`:

    | Frame | `draws` | `draw_calls` | `pipeline_binds` | `buffer_binds` | `texture_binds` | `storage_binds` | `uniform_pushes` |
    |---|---|---|---|---|---|---|---|
    | (a) 4 draws of one mesh, in order | 4 | 4 | 1 | 1 | 0 | 0 | 5 |
    | (b) the same, order-independent | 4 | 1 | 1 | 1 | 0 | 0 | 2 |
    | (c) 65 such draws, order-independent | 65 | 2 | 1 | 1 | 0 | 0 | 3 |
    | (c) again, the renderer shut down and initialized again with `SL_RENDER_MOTION_VECTORS` | 65 | 3 | 1 | 1 | 0 | 0 | 4 |
    | (d) indexed meshes A, B, A, in order | 3 | 3 | 1 | 6 | 0 | 0 | 4 |
    | (e) a mesh with texture coordinates, textures T1, T1, T2, in order | 3 | 3 | 1 | 1 | 2 | 0 | 4 |
    | (f) a skinned mesh, 2 draws in one view and 1 in a second | 3 | 3 | 2 | 2 | 0 | 2 | 5 |
    | (g) a combiner draw with constant alpha and `SL_BLEND_ALPHA` | 1 | 2 | 2 | 1 | 1 | 0 | 4 |
    | (h) frame (a) presented again | as (a) | | | | | | |
    | (i) a 2D layer view with a draw, no window | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

    (a) pushes four vertex blocks and one fragment block, its key repeating after; (b) one of each; (c) 64 instances a push, 31 with motion vectors; (d) a vertex and an index binding at each change of mesh; (e) a sampler set at each change of texture; (f) the pipeline, mesh and storage buffers again in the second view, and one fragment push per view; (g) the generate block, pushed though the material has no generators, the vertex block, and a fragment push in each pass. The file's other cases and their readbacks are unchanged.
  - **`core_render`:** on the null sink, a frame of draws submitted and presented leaves all seven 0.
  - **`gpu_window`:** in "the 2D layer draws over the main target", after the loop, one more `sl_render_present` adds 0 (the main target's view draws nothing) and a window present adds `draws` 1, `draw_calls` 1, `pipeline_binds` 1, `buffer_binds` 1, `uniform_pushes` 2, the others 0.
  - **`gpu_render_budget`:** each run prints the counts a present. On the GPU sink it checks, for plain and classic materials: in order, 5,000 draws in 5,000 draw calls a present; order-independent, 5,000 draws in 448 calls. Draw `i` is in view `i % 4` with mesh `i % 64` and material `(i / 7) % 32`; that pair repeats every 448 draws and is different for each within them, each pair in one view, so a present has 448 batches of at most 12 draws, each one call. `render_budget` on the null sink is unchanged.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink changes); ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library.
- **Docs:**
  - rendering.md, Frames, Cost: the counts, what they leave out, and the budget's numbers.
  - validation.md: Performance budgets, the counts `gpu_render_budget` prints and checks; Port goldens, Retained models, a merging step reports what it saved as `sl_render_stats`' draw calls, bindings and pushes.
  - roadmap.md: row 7a done.

#### Step 7b: the port's measured run

- **Does:** `sonar/measure.h`, a core module that times a run frame by frame: the game thread hands it each frame after its submit and waits while the main thread presents that frame once, on the GPU sink with no window. Animal Crossing's port gains `--measure`, which measures the title demo from play's first frame to the tick limit, and `--reference`, which draws every emu64 task with the console's emu64 through the SDK's GX units and the GX front end, into the game's own frame, in place of the kit.
- **Why:** the row asks for the port's CPU time per tick and per present, with the counts, beside the GX front end drawing the original emu64 in the same build, as the baseline that 7c to 7g are measured against, and the M6 exit publishes the same pair for the town replay. Nothing presents a headless run's frames today, so the counts (7a) stay 0, and nothing times the port. The reference runs only as `--diff`'s second capture, which ends at play's first frame and restores the GX state after each task. Timing a run is the same for any port whose game threads run under `os`: one at a time, under its one CPU token. So it is in core, as the goldens' hand-off is (`sonar/goldens.h`), for every port.
- **Found by a prototype** (a port-side hand-off, `--measure` and `--reference` in the port; never committed):
  - **The reference is correct.** Through the main front end, every frame, it passes all 16 of `ac_port_goldens`' scenes against the same Dolphin references: the logo's within 0.35% of their pixels and play's within 0.44%, as the kit's do.
  - **The game runs the same with either renderer.** To play's first frame the reference's line has the same tick, retrace, DVD, audio and sound fields as the play line, and at tick 1200 so do the kit's and the reference's measured lines, which also measure the same 643 frames. The reference's frame hash is the same run after run.
  - **The run.** The title demo's town is play from tick 557 to 4193, then the title, then a second demo from tick 4371, so the town is ticks 557 to about 4190. One game frame comes nearly every tick: to tick 4100, 3539 frames over 3542 ticks.
  - **The counts are the same run after run.** All but the times were the same, once the run's lines were printed at the limit on the game thread. A first try printed them on the main thread while the game ran on, and there the kit's `compiles` and the reference's GX bytes differed between runs.
  - **Neither renderer overflows past play's first frame.** No invalid frame, view past 256, refused frame or reference palette overflow up to tick 5000.
  - **The cost of a test run.** On lavapipe a 1200-tick measured run takes about 7 seconds.
  - **The town on the default device** (an RTX 3090 on NVIDIA's driver, an Intel Core Ultra 7 265K, the port's RelWithDebInfo build), ticks 557 to 4100, 3539 frames, medians a frame:

    | | game | prepare | present | draws | buffer binds | uniform pushes | storage binds |
    |---|---|---|---|---|---|---|---|
    | the kit | 0.41 ms | 0.07 ms | 0.18 ms | 161 | 164 | 488 | 5.9 |
    | the reference | 2.00 ms | 0.06 ms | 0.18 ms | 150 | 7.7 | 239 | 0 |

    The counts are averages a present. Both have 17 pipeline and 108 texture bindings a present, and one draw call a draw.

    The kit had compiled 151007 programs by tick 1200 (its `compiles`, as built). As built, the counts are the prototype's and the times within the spread of its runs (the port's notes, Measured runs). On lavapipe, whose rendering shares the CPU, the game's medians were 0.37 ms and 1.75 ms, and single presents took up to 690 ms, so tests hold counts, never times.
- **Settled here:**
  - **`sonar/measure.h`:**
    ```c
    /* Measured runs (validation.md, Performance budgets, Measured runs): a run timed frame by frame on the GPU sink,
       each frame presented once at alpha 1, so that what the render module counts at its presents (sl_render_stats)
       is the same run after run.

       Frames. The game thread calls sl_measure_frame after each sl_frame_submit it measures, and waits there while the
       main thread, in sl_measure_serve, presents the frame (sl_render_present: the main target, with no window). No
       later frame can be submitted meanwhile.

       Times, on the host's monotonic clock, in nanoseconds:
       - game: from one sl_measure_frame's return to the next call: what the game did for the next frame, its recording
         and submit included. Under os (os.h) the game threads run one at a time, under its one CPU token.
       - prepare: sl_render_stats' prepare_ns from the end of the previous present to the end of the frame's: the render
         worker's preparation of the frame.
       - present: sl_render_present's own work, its time less the present_wait_ns it adds.
       The first frame has no game or prepare time: its game time has no start, and its prepare holds the frames
       submitted before it. Each time's median is of the first max_frames frames timed, its count, total and maximum of
       every one. */

    typedef struct sl_measure_time {
        uint64_t count;     /* frames timed */
        uint64_t total_ns;
        uint64_t median_ns; /* the lower of the middle two for an even count; 0 for none */
        uint64_t max_ns;
    } sl_measure_time;

    typedef struct sl_measure_stats {
        uint64_t frames; /* frames presented */
        sl_measure_time game;
        sl_measure_time prepare;
        sl_measure_time present;
    } sl_measure_stats;

    /* Starts measuring, keeping up to max_frames of each time for the medians, allocated now: nothing allocates after.
       SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while open,
       SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_INVALID_ARGUMENT for a max_frames of 0,
       SL_ERROR_OUT_OF_MEMORY. Main thread, after sl_render_init. */
    SL_API sl_result sl_measure_open(uint32_t max_frames);

    /* The frame submitted last: waits until sl_measure_serve has presented it. After a stop it returns SL_OK at once,
       timing nothing; after a failed present, that present's error at once. SL_ERROR_NOT_INITIALIZED while not open.
       Game thread, after each sl_frame_submit measured and before the next; one thread at a time. */
    SL_API sl_result sl_measure_frame(void);

    /* Presents each frame sl_measure_frame hands over, once, until sl_measure_stop: SL_OK then; a present begun is
       finished and timed first. A failed present's error, after which it measures nothing. SL_ERROR_NOT_INITIALIZED
       while not open. Main thread. */
    SL_API sl_result sl_measure_serve(void);

    /* Stops measuring: sl_measure_serve returns, and a frame waiting for a present not begun returns, untimed. Ignored
       while not open. Any thread. */
    SL_API void sl_measure_stop(void);

    /* The times so far. SL_ERROR_NOT_INITIALIZED while not open, SL_ERROR_INVALID_ARGUMENT for a NULL out. Any
       thread. */
    SL_API sl_result sl_measure_get_stats(sl_measure_stats* out);

    /* Stops measuring, waits for sl_measure_frame calls to return and frees what open allocated. sl_shutdown does this
       too, before the renderer. Main thread, not while sl_measure_serve runs. */
    SL_API void sl_measure_close(void);
    ```
  - **The module as built** (`src/core/measure.cpp`), like the goldens' hand-off: one mutex and one condition variable; the game thread posts its frame and waits, and the main thread takes it, presents, times and marks it done. A frame taken is always finished. Each time is kept in an array of `max_frames` values, allocated at open with a scratch array the size of one. `sl_measure_get_stats` copies each into the scratch array under the mutex and takes its median with `std::nth_element`, so it allocates nothing. The game time is read with `sl_time_now_ns` at the call's entry, before the lock, and its start when the call returns. That is the host clock, which only the time source, the presenter and performance counters read (`sonar/base/time.h`). These are performance counters, and the game never sees them.
  - **`ac_port --measure`:**
    - It runs headless and deterministic, as a plain run does, but on the GPU sink with no window. Play's first frame does not end it.
    - After `sl_render_init` the main thread opens the module with the tick limit as `max_frames`, at most `UINT32_MAX`, and serves until the run ends.
    - The GX glue's `ac_frame_end` calls `ac_measure_frame` after its submit and `ac_emu64_frame_submitted`. From the frame that holds play's first task on, that calls `sl_measure_frame` and keeps `sl_tick_count()` at the first call and at the latest.
    - **At the limit,** `stop_at_limit`, on the game thread:
      - when play's first frame has not come, it prints the `limit` line and exits 1, as today;
      - otherwise it calls `sl_measure_stop` and prints, from `sl_measure_get_stats` and `sl_render_get_stats`:
        ```
        ac_port: measure <kit|reference> frames <n> ticks <n> game <median> <max> <total> prepare <median> <max> <total>
            present <median> <max> <total> draws <n> calls <n> pipelines <n> buffers <n> textures <n> storage <n> pushes <n>
        ```
        on one line. Times are in nanoseconds. `ticks` runs from the first measured frame's tick to the last's, the span the game's total covers, so the CPU time a tick is the total over the ticks. The counts are `sl_render_stats`' totals, all the run's presents being the measured ones.
      - Then the report line, named `measured`, with the play line's fields, and exit 0.

      Printing on the game thread at the limit, which is a retrace, makes both lines the same run after run. No present runs then, since the game thread waits in `sl_measure_frame` for each.
    - `sl_measure_serve` failing prints its error and exits 1, and so does `sl_measure_frame` failing.
    - With `--window`, `--goldens` or `--diff` it is refused, exit 2.
  - **`ac_port --reference`:**
    - **The kit is gone.** The kit is not created, and every call the glue makes on it is skipped: `emu64_refresh`'s, `emu64_texture_cache_data_entry_set`'s, `ac_emu64_written`'s and `ac_emu64_forget_actor`'s. The owner markers are not written, so the game's lists are the console's, and `unowned` stays 0. The report line's kit fields read 0.
    - **The console's emu64 instead.** The emu64 entry points the game calls go to the console's emu64, the reference, in the console's order, as `--diff`'s reference task calls them: `emu64_init`, `emu64_set_ucode_info` and `emu64_set_first_ucode` latched and called before the task, then `emu64_taskstart` and `emu64_cleanup`; `emu64_refresh`, `emu64_texture_cache_data_entry_set` and `emu64_set_aflags` at once.
    - **Into the game's own frame.** `emu64_taskstart` takes the open frame with `ac_frame_task`, as the kit's task does, and runs the reference's task only when the frame was given. The reference's GX goes to the main front end, recorded into the game's frame after the draws before it and before those after it. The GX state it leaves stays, as on the console, where `--diff` restores it.
    - **The reference's buffers.** `OSInit` carves them from the arena under `--reference` as under `--diff`, so the heaps start 0x14400 bytes later and the frame hash is the reference's own.
    - **Its line.** It is named `reference` where the kit's is named `play`, and ends with ` palette-overflows <n>`, emu64's palettes refused past its buffer (`emu64_ref_palette_overflows`). The `measured` line ends with it too under `--reference`.
    - **The flags it takes.** With `--measure`, the measure line reads `reference`. With `--goldens`, the reference's frames are captured. With `--window`, `--diff` or `--validate`, it is refused, exit 2.
  - **The baseline** in the port's notes:
    - **The runs:** `--measure` and `--measure --reference` with `--ticks 4100`, the town to just before its end, on the default device, three runs of each.
    - **Each figure:** the median of the three runs'.
    - **What it gives:**
      - the frames and ticks;
      - the medians and maxima of the three times;
      - the CPU time a tick, the game's total over the ticks;
      - each count, a present.
    - **Where it ran:** the host, its GPU and driver, and the build type.
- **Files:** sonarlib's `include/sonar/measure.h`, `src/core/measure.cpp`, `src/core/CMakeLists.txt`, `src/core/runtime/init.cpp` (`sl_shutdown`), `tests/gpu/measure_test.cpp`, `tests/CMakeLists.txt`, `tests/unit/core/c_headers.c`, and the docs below. The port's `port/adapter/main.c`, `emu64_glue.c`, `dolphin_gx.c`, `dolphin_os.c`, `ac_port.h` and `include/port/emu64_glue.h`; `port/tests/measure_test.cmake` and `goldens_test.cmake`; `port/CMakeLists.txt`; `port/README.md` and `port/NOTES.md`.
- **Behavior kept:**
  - In sonarlib, every frame hash, pixel, readback, golden and counter; no other module changes.
  - In the port, the play line, `ac_port_play`, `ac_port_diff`, `ac_port_window`, the kit's goldens and `ac_seam_audit`'s counts are unchanged. Without the two flags nothing new runs.
- **Leaves out:**
  - Presenting between frames at a display's rate. The measured run presents each frame once, and the 144 Hz and 360 Hz presents are step 9's and the M6 exit's.
  - The town replay and input replays: the title demo's town stands in.
  - Holding the port's times to a budget: no reference machine profile runs them (validation.md, Performance budgets). Tests hold counts and never times.
  - Times frame by frame in a file, and the overlay showing them.
  - A test of a failed present, which the GPU sink cannot be made to fail on demand.
  - `--reference` in a window, and moving the reference out of `ac_port` (step 10).
- **Proof:**
  - **`gpu_measure`,** a new gpu-tier test on the 64 x 64 target, a game thread (`std::thread`) submitting frames of 3 draws of one mesh while the main thread serves:
    - "gpu measure: each frame presented once, timed and counted": 10 frames, the game thread sleeping 2 ms before each submit after the first, then stopping; serve returns `SL_OK`. Checks:
      - `frames` 10;
      - `game.count` and `prepare.count` 9, `present.count` 10;
      - the game's median at least 2 ms, and every median at most its maximum, and that at most its total;
      - `sl_render_stats` with `frames_submitted` and `frames_presented` 10 and `draws` 30.
    - "gpu measure: medians of the first max_frames, the rest in counts, totals and maxima": opened with 4, 10 frames, the first five 1 ms apart and the rest 50 ms. The game's count is 9, its median under 50 ms and its maximum at least 50 ms.
    - "gpu measure: a frame waiting at the stop returns untimed, later ones at once, and close forgets": a frame posted with no one serving returns `SL_OK` at a stop from the main thread, with `frames` 0. The next returns at once. After close, `sl_measure_frame` and `sl_measure_get_stats` give `SL_ERROR_NOT_INITIALIZED`, and open works again.
    - "gpu measure: open, frame, serve and stats refuse what they cannot do":
      - open before `sl_render_init` gives `SL_ERROR_NOT_INITIALIZED`;
      - open on the null sink gives `SL_ERROR_UNSUPPORTED`;
      - a `max_frames` of 0 gives `SL_ERROR_INVALID_ARGUMENT`;
      - a second open gives `SL_ERROR_ALREADY_INITIALIZED`;
      - frame, serve and stats while not open give `SL_ERROR_NOT_INITIALIZED`;
      - a NULL out gives `SL_ERROR_INVALID_ARGUMENT`.
  - **`core_c_headers`** includes `sonar/measure.h`.
  - **`ac_port_measure`,** a new port test (`port/tests/measure_test.cmake`). It runs through SDL's offscreen driver and lavapipe, and is skipped without the disc or lavapipe. It imports the disc and runs:
    - **five runs:**
      - `ac_port` once and `--reference` once;
      - `--measure --ticks 1200` twice;
      - `--measure --reference --ticks 1200` twice.
    - **The plain `--reference` run:**
      - exits 0 with a `reference` line;
      - its tick, retrace, DVD, audio, loud, dsp and sound fields are the play line's;
      - its `palette-overflows` is 0.
    - **Each measured run:**
      - exits 0 with one measure line and one `measured` line;
      - its two runs' lines are the same once the nine times are taken out;
      - `frames`, `ticks`, `draws` and `calls` are above 0;
      - `invalid`, `problems`, `overflows` and the GX glue's five counts are 0, and so are the kit's `refused` and `views`, and the reference's `palette-overflows`.
    - **The kit's and the reference's measured runs** have the same `frames` and `ticks`, and the same tick, retrace, DVD, audio, loud, dsp and sound fields.
    - It prints every line.
  - **`ac_port_goldens`** runs the port's capture a second time with `--reference`, into `goldens/port-reference`, and compares it with the same Dolphin references. All 16 scenes pass, as the kit's do.
  - **The baseline:** the port's notes give the numbers above (Settled here), from runs of the step as built.
  - **Gates:** dev `check-tests`; `gpu`; ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - validation.md, Performance budgets: measured runs (`sonar/measure.h`), what each time holds, that tests hold their counts and not their times, and that a port's numbers are its baseline in its notes, not yet held to a budget. Port goldens: the reference's goldens.
  - architecture.md, Threads: the exception that a port's goldens and measured runs make, where the game thread waits in `sl_goldens_frame` or `sl_measure_frame` for the main thread's present.
  - porting-model.md: "A port's measured run", after "A port's goldens": the flag, the GPU sink with no window, `sl_measure_frame` after each submit from where the measured part begins, `sl_measure_serve` on the main thread, the stop and the lines printed on the game thread at the end, and a reference run where the port keeps the original renderer.
  - roadmap.md: the 7b paragraph points here; "Steps 2a to 7b are specified", "Steps 7c to 10"; row 7b done.

#### Step 7c: shared mesh buffers

- **Does:** the GPU sink keeps retained meshes (`sl_mesh_create`) in device buffers they share: one vertex buffer per stride and one index buffer per index size, each mesh at a range of its own. A draw binds the shared buffers and draws from the mesh's first vertex and first index, so draws of different meshes bind them once. A destroyed mesh's ranges are used again once the GPU has finished the presents that could have drawn it.
- **Why:** the row asks for `buffer_binds` to fall with every hash and pixel kept ([rendering.md](rendering.md), Merging). Today each retained mesh has a vertex and an index buffer of its own, and `draw_view` binds both at every change of mesh, 199 times a present in the port's measured run on lavapipe. Draws that bind the same buffers are also what 7g's indirect calls need.
- **Found by a prototype** (counters in the GPU sink, printed every 200 presents of the kit's `--measure --ticks 1200` run on lavapipe; never committed):
  - **The kit's meshes are few and stay.** 182 retained meshes were created and 96 destroyed, with at most 86 alive. 178 were of stride 40 with 16-bit indices, holding at most 103,560 vertex and 10,272 index bytes; 4 were of stride 84 with 32-bit indices, 1,344 and 96 bytes, all destroyed. Each creation took 81 µs on lavapipe, its upload included. So creating meshes costs the port nothing worth merging, and one buffer per stride and per index size holds them all.
  - **The bindings.** Counting what `draw_view` would bind with one buffer per stride and per index size, the first 600 presents took 12,607 buffer bindings, 21.0 a present, against 199 as built (127,981 over 643 presents), 89% fewer. 9.8 a present are frame meshes' (`sl_frame_mesh`), which this step leaves as they are (Leaves out). The rest are each view's first retained mesh and the first after each frame mesh.
- **Settled here:**
  - **Pools.** A pool per stride holds the retained meshes' vertices, and one per index size (16 and 32 bits) their indices: one buffer each while it holds them, as decided ([Steps 7a to 7h](#steps-7a-to-7h-merging-in-core)). A pool's first buffer is 1 MiB for vertices and 256 KiB for indices, or the mesh's size when larger. When a mesh fits in none of a pool's buffers, the pool gains a buffer twice the size of its newest, or the mesh's size when larger, at most 256 MiB unless the mesh needs more. A buffer is never moved or made again: the presenter binds the buffers of the meshes the frames it draws hold while the game thread creates meshes, so a buffer a mesh is in stays until the mesh is destroyed. A buffer left with no mesh is released, unless it is its pool's only one. Meshes the sink cannot draw take no range.
  - **Ranges.** A mesh's vertices start at an offset that is a multiple of both its stride and 4 bytes, and its indices at a multiple of 4 bytes, each range rounded up to 4 bytes, since copies on some backends (Metal) work in multiples of 4. A range is the first that fits, from the lowest offset of the oldest buffer. `MeshMirror` gains the mesh's first vertex (its offset over its stride) and first index (its offset over its index size), and its buffers' offsets are 0.
  - **Drawing.** `draw_view` binds vertex and index buffers by what it binds, not by which mesh: it binds the vertex buffer when the buffer, offset or, for a frame mesh, the previous frame's binding differs from what it bound last, and the index buffer when the buffer, offset or index size differs. The frame meshes' blend is pushed with their vertex binding, as today. `draw_indexed` takes the mesh's first index plus the range's first, with the mesh's first vertex as its vertex offset; an unindexed draw starts at the mesh's first vertex plus the range's first. 16-bit indices reach past vertex 65,535 this way, since the vertex offset is added after the index is read. Frame meshes and particle sets keep their first vertex and first index at 0, so they draw as today.
  - **When a range is free again.** A mesh is destroyed (`mesh_destroyed`, on the game thread) only once no frame the presenter holds can draw it (`Renderer::collect`), so every present that drew it has been submitted. The sink numbers its presents: each `present` adds one to an atomic count after its submit. A destroyed mesh's ranges are tagged with that count plus one, and become free once a present of that number or later has finished on the GPU. The present's submit carries a fence when none is outstanding; each present first checks the outstanding fence and, once it has signaled, stores its present's number as the count completed (an atomic) and releases it at the next present. (Corrected when built: released at once, the fence went back to SDL_GPU's pool before SDL had cleaned up its command buffer, which it does at a later submit; the next submit reset the fence for itself, so that command buffer stayed in flight until the new one finished, its uniform buffers out of the pool, and `gpu_render_budget`'s presents took up to 0.6 ms longer.) Nothing waits on a fence, so presents keep today's pacing. A window's present, which draws the 2D layer outside the sink's present, is covered as well: SDL_GPU submits all work to one queue, and a fence signals once all work submitted before it has finished (the Vulkan specification's fence signal operation covers every command earlier in submission order). Freed ranges are taken back when the game thread next allocates, joined with their free neighbors.
  - **Uploads.** A mesh's vertices and indices still go through one transfer buffer and one copy pass, now at its ranges' offsets, without cycling: cycling gives a buffer new memory, without the other meshes in it. The upload is submitted before any frame that draws the mesh, as today, and a range used again was last read by work that has finished.
  - **The allocator** is a class of its own, `render/buffer_ranges.hpp` and `.cpp`, built in every configuration and tested on its own:
    ```cpp
    // The byte ranges of one buffer the GPU sink shares between meshes: those in use, those free, and those given
    // back that the GPU may still read, each with the present number after which it is free. Game thread.
    class BufferRanges {
      public:
        static constexpr uint32_t none = UINT32_MAX;
        // Empty, holding capacity bytes.
        explicit BufferRanges(uint32_t capacity);
        // A range of size bytes at a multiple of align, the first that fits from offset 0, after taking back the
        // ranges given back with a present number at most completed. none when none fits, or out of memory.
        uint32_t allocate(uint32_t size, uint32_t align, uint64_t completed);
        // Gives back an allocated range, free once a present numbered `after` or later has completed. A range that
        // cannot be recorded for want of memory is never used again, and logged once.
        void release(uint32_t offset, uint32_t size, uint64_t after);
        uint32_t capacity() const;
        uint32_t used() const; // bytes allocated and not given back
    };
    ```
    The free ranges are kept sorted by offset with neighbors joined, so a free range never touches another.
  - **The count.** `buffer_binds` counts as 7a defined it: each `bind_vertex_buffers` and each `bind_index_buffer` in `draw_view`.
- **Files:** `src/core/render/gpu_sink.cpp`; `src/core/render/buffer_ranges.hpp` and `buffer_ranges.cpp`, new; `src/core/CMakeLists.txt`; `tests/unit/core/buffer_ranges_test.cpp`, new, and `tests/CMakeLists.txt`; `tests/gpu/render_test.cpp`; `tests/synthetic/render_budget_test.cpp`; the docs below. The port's `port/NOTES.md`.
- **Behavior kept:** every frame hash, pixel, readback and golden; every count but `buffer_binds`; the null sink. In `gpu_render`'s "draw counts in sl_render_stats", only (d)'s `buffer_binds` changes, from 6 to 2. The port: every test, with its lines and hashes, unchanged.
- **Leaves out:**
  - Frame meshes and particle sets. Each frame's are in its slot's buffer at the offsets its data has, with the previous frame's bound beside them; sharing a binding would mean placing them by stride in the slot's buffer. They keep 9.8 of the port's 21 bindings a present.
  - Sizing the pools from `sl_render_desc`, and compacting a pool's buffers into one.
  - Uploading several meshes in one copy pass.
  - The `gl` backend, as decided.
- **Proof:**
  - **`core_buffer_ranges`,** a new unit test:
    - "buffer ranges: first fit at aligned offsets": in 1,000 bytes, ranges of 80 at 40, 120 at 40 and 12 at 4 are at 0, 80 and 200; one of 800 at 4 gives `none`; `used` is 212. (Corrected when built: a range of 12 at a multiple of 12 is at 204, and the 788 bytes left hold a range of 700.)
    - "buffer ranges: a range given back is free only once its present completed": the range at 80 given back after present 5; a range of 120 at 40, with 4 completed, is at 240; again with 5 completed, at 80.
    - "buffer ranges: neighbors join": the ranges at 0 and 80 given back after present 1, then with 1 completed a range of 200 at 40 is at 0.
    - "buffer ranges: an aligned range leaves the bytes before it free": in 100 bytes, a range of 4 at 4, then one of 40 at 40, are at 0 and 40; one of 32 at 4 is then at 4.
    - "buffer ranges: all given back": every range given back and taken back leaves `used` 0, and one range of the capacity fits at 0.
  - **`gpu_render`,** a new case, "gpu render: shared mesh buffers": the 64 x 64 target, one view, draws in recorded order; meshes of positions only (stride 12) and indexed with 16-bit indices unless given, each a square in clip space; an opaque white material with no combiner; draws with no transforms. Counts as 7a's case works them, by hand from `draw_view`, the order being draws, draw calls, pipeline, buffer, texture and storage buffer bindings, and uniform pushes:

    | Frame | Counts | Pixels |
    |---|---|---|
    | (a) meshes A, B and C, one square each, left, middle and right | 3 3 1 2 0 0 4 | the three squares' centers white, the gaps between them black |
    | (b) mesh D of two squares, left and right, 12 indices; one draw of indices 6 to 11 | 1 1 1 2 0 0 2 | the right square's center white, the left's black |
    | (c) unindexed meshes E and F, left and right | 2 2 1 1 0 0 3 | both centers white |
    | (d) mesh G of stride 12, then H of stride 16 (positions and 4 bytes after), then G | 3 3 3 4 0 0 4 | G's and H's centers white |
    | (e) mesh I with 16-bit indices, J with 32-bit, then I, one stride | 3 3 1 4 0 0 4 | I's and J's centers white |
    | (f) A, then mesh K of 100,000 vertices of stride 12, its square in the first four, then A | 3 3 1 4 0 0 4 | A's and K's centers white |
    | (g) 100 rounds: mesh L created with its square at round `n` % 3, drawn, presented and read back, then released | — | each round only its square's center white |

    (a) one vertex and one index binding for the three; (b) the range's first index plus D's; (c) one vertex binding; (d) a vertex binding at each change of stride, one index binding, and a pipeline binding at each change, since the stride is in the key; (e) an index binding at each change of index size; (f) K, at 1.2 MB, in a second vertex buffer, its indices in the same index buffer; (g) a released mesh's ranges used again, its readback never another round's square. Where the build counts otherwise, the case and this spec are corrected together, with the reason.
  - **`gpu_render`:** in "draw counts in sl_render_stats", (d) is 3 3 1 2 0 0 4. The file's other cases and their readbacks are unchanged.
  - **`gpu_render_budget`:** on the GPU sink, every present has 8 buffer bindings, in order and order-independent, with either kind of material: each view binds the vertex and index buffer once, its 64 meshes being of one stride and index size. Before, 10,000 in order and 862 or 842 order-independent.
  - **The port's measured runs** (`ac_port_measure`) pass as they are; their `buffers` fall.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside the baseline; and `gpu_render_budget`'s times beside 7b's in rendering.md, Cost.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink changes); ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - rendering.md, GPU sink, Meshes: the pools, ranges and first vertex, and when a range is free again. Frames, Cost: the budget's buffer bindings and times. Merging: retained meshes of one stride share buffers, done; frame meshes do not.
  - validation.md, Performance budgets: `gpu_render_budget` checks 8 buffer bindings a present.
  - roadmap.md: the 7c paragraph points here; "Steps 2a to 7c are specified", "Steps 7d to 10"; row 7c done.
  - The port's notes, Measured runs: the runs after 7c.

#### Step 7d: per-draw values in storage buffers

- **Does:** the GPU sink writes each present's per-draw values, the values it pushes as uniforms today, as 16-byte rows into one storage buffer, uploaded once before the main pass. A draw's shaders find its rows through a per-instance table, an instance-rate vertex attribute read from the call's first instance. The values are computed on the CPU exactly as today, and the shaders read the same bytes they read from their uniform blocks today. A one-pass batch's instances are drawn in one call however many there are, and no draw pushes uniforms but a particle draw's one.
- **Why:** the row asks for `uniform_pushes` to fall with every hash and pixel kept ([rendering.md](rendering.md), Merging). Today a draw call pushes its vertex block, and its fragment, generate and light blocks when they change: 357,806 pushes in the port's measured kit run after 7c, 556 a present, and 177,862 in the reference's, each copied by SDL_GPU into a uniform buffer and bound to a descriptor. The push sizes cap a call at 64 instances, 31 with motion vectors, 51 or 28 skinned and 32 lit. And 7g's indirect calls cannot push between their draws, so their values must already be on the GPU, read by each draw's first instance ([Steps 7a to 7h](#steps-7a-to-7h-merging-in-core)).
- **Found by a prototype** (counters in the GPU sink sizing the rows each present would write, over 600 presents of the kit's `--measure --ticks 1200` run on lavapipe; never committed):
  - **The rows.** The 600 presents drew 3,752 views and 110,142 instances, with no particle draws, and would write 1,309,447 instance rows, 2,521,772 fragment rows, 2,808,264 generate rows and 4,581,654 light rows, each block written when it differs from the last one written in its view, as pushes are today. The most in one present was 20,816 rows, 333 KB.
  - **Light blocks repeat.** Of the 109,087 light blocks the instances need, only 3,395 differ from the one written before them: the lights and colors stay while the instance's eye rows, which today share the light block, change. With the eye rows in the instance's record and a light block written only when its contents differ, a present writes about 11,300 rows, 181 KB, on average.
  - **Pushes left.** With the values in the buffer, the 995 pushes of the frame meshes' blend go too, the blend being one row a present.
- **Settled here:**
  - **The records buffer.** One GPU buffer, usage vertex and graphics storage, of 16-byte rows, with an upload transfer buffer of its size. Both start at 512 KiB and grow to the next power of two that holds a present's rows and table: the old ones are released (SDL_GPU destroys them once the GPU is done) and new ones made. A present needing more than 128 MiB, Vulkan's least `maxStorageBufferRange`, draws none of its views and logs once, as a frame the sink cannot draw does today. The transfer buffer is mapped with cycling and the upload cycles the GPU buffer, so a present never waits for the last one's reads.
  - **The rows,** each block in the layout its uniform block has today, byte for byte:
    - row 0: the present's blend, `BlendUniforms`, which the frame meshes read in place of their push;
    - one row a view that draws: its pixels per clip unit, x and y, then 0 and 0, which motion vectors read;
    - a record for each mesh instance: row 0 four `uint`s, its generate block's row, its light block's row, where its transforms' handles start in its slot's `SkinRefs` (today's `joints[0]`), and its view's row; then its clip from model, four rows as `store_columns` stores them; with motion vectors the last present's, four more; lit or embossed, its six eye rows, as `LightUniforms::eye[n]` today (Corrected when built: the matrix's rows, `Mat44::m` as it is, which the shader builds a `float4x4` from row by row; `store_columns` stored columns for the uniform block's column-major `float4x4`, and both give the shader the same matrix);
    - a particle draw's record: row 0 as an instance's, its clip and with motion vectors its last clip, then its four axes rows, as `ParticleUniforms::axes`;
    - a fragment block: `DrawUniforms`, 2 rows, or `CombinerUniforms`, 44 rows;
    - a generate block: `GenerateUniforms` through its last generator's rows, 3 rows and 6 a generator;
    - a light block: `LightUniforms` without its eye rows, 42 rows: the channels, the colors and the lights.
  - **When blocks are written.** A fragment block is written where `push_fragment` pushes today: when the fragment key differs from the last written in the view, and always for a draw whose values blend, which then has a block of its own; a two-pass batch's second pass has its own block, with the constant alpha. A generate block is written when its contents differ from the last generate block written in the view, and a light block when its contents differ from the last light block written in the view, a blended draw's registers included.
  - **The table.** After the rows, the same buffer holds a table of two `uint`s an instance and pass, its record's row and its fragment block's row; a call's instances are consecutive entries, and the call draws from its first entry as its first instance. The mesh binds the buffer at the table's offset as an instance-rate vertex buffer with a new `VertexFormat::uint2` attribute: vertex buffer 1 and attribute location 15 for a mesh without blend or joints, buffer 2 and location 15 for a frame mesh (`MESH_BLEND`, which reads its previous positions from buffer 1 at location 11), and buffer 1 at location 11 for a mesh with joints (whose joint indices are at location 15). The table is bound in the same `bind_vertex_buffers` call as the mesh's vertices, so `buffer_binds` is unchanged. A two-pass batch's second pass has entries of its own, the same records with the second pass's fragment block.
  - **The shaders.**
    - Records are a `ByteAddressBuffer`, read with `Load4(row * 16)`. SDL_GPU's D3D12 backend views every storage buffer as raw (`R32_TYPELESS` with `D3D12_BUFFER_SRV_FLAG_RAW`), which `ByteAddressBuffer` is, so the skin buffers, `StructuredBuffer`s today, become `ByteAddressBuffer`s too as they move slots.
    - Vertex stage: records at `t0`, then the skin buffers, the transforms at `t1`, the references at `t2` and, with motion vectors, the last present's transforms at `t3`. Fragment stage: records after the samplers, `t0` for `mesh.frag`, `t1` for `mesh_textured.frag` and `t8` for the combiner's, in `space2`.
    - The vertex shader reads its record's rows where it reads its uniform blocks today, row by row with no copy into an array, builds each matrix from its four rows as the uniform block's layout gives it, and multiplies as today. It passes the fragment row to the fragment shader as a `nointerpolation uint` at location 12, which the fragment shader reads its block from.
    - A particle draw keeps one push, at vertex `b0`: its record's row and its fragment block's row, since its instances are its particles.
    - The mesh and particle shaders are built as `STORAGE_SOURCES`, with no GLSL or ESSL; the `gl` backend, not built, will need its own path for them, as skinning does ([rendering.md](rendering.md), Skinning). 16-byte rows fit an `RGBA32UI` texture read with `texelFetch` on GL 3.3, GLES 3.0 and WebGL2, so that path stays open for Android and the web.
  - **Binding.** In each view that draws, at its first draw, one `bind_storage_buffers` for the vertex stage, the records, and with them the skin buffers when the frame has joints, and one for the fragment stage, the records. A stage reads at most 4 storage buffers, Android's least.
  - **Calls.** The push limits go: a batch's instances that do not blend are one call. A two-pass batch keeps today's calls, each of as many instances as one push held (64, 31 with motion vectors, 51 or 28 skinned, 32 lit or embossed), its first pass then its second: a pass-2 write depends on the depth the instances drawn before it left, so drawing all of a batch's first pass before its second would change pixels under some depth compares (`SL_DEPTH_NEQUAL`), which no merging step may ([rendering.md](rendering.md), Merging). Only order-independent batches have more than one instance, and the port has no two-pass draw.
  - **When the rows are written.** `present` writes every view's records, table and a list of its calls before the main pass, into arrays the presenter keeps, through the logic that decides `draw_view`'s draws and skips today; a view that is not ready is prepared first, as today, and one that fails writes nothing and is not drawn. It uploads them in a copy pass before `begin_main_pass`, after the transforms' copy. `draw_view` then encodes from the call list: viewport, scissor and clear, the storage bindings, pipelines, vertex and index buffers, samplers and draws. The 2D layer's `draw_layer` writes and uploads its own rows on the window's command buffer before its pass, into the same buffers, cycled. (Corrected when built: the rows go straight into the transfer buffer, mapped with cycling when the records begin, and only the table and the call list into arrays, the table copied in after the rows at upload; rows that outgrow the buffers move, with those written so far, to new ones of the next power of two as they are written. Staged in an array and copied at upload, they made three of the budget's four presents slower than the pushes they replace.)
  - **The counts.** As 7a defined them. `storage_binds` gains the two bindings a drawing view; `uniform_pushes` counts the particle pushes alone.
- **Files:** `src/core/render/gpu_sink.cpp`; `src/gpu/include/gpu/types.hpp` and `src/gpu/sdlgpu/sdlgpu_device.cpp` (`VertexFormat::uint2`); `shaders/mesh.hlsli`, `particles.hlsli`, `mesh.frag.hlsl`, `mesh_textured.frag.hlsl`, `mesh_combiner.frag.hlsl` and the variants that include them; `shaders/CMakeLists.txt`; `tests/unit/shaders/library_test.cpp`; `tests/gpu/render_test.cpp`; `tests/gpu/window_test.cpp`; `tests/synthetic/render_budget_test.cpp`; the docs below. The port's `port/NOTES.md`.
- **Behavior kept:** every frame hash, pixel, readback and golden; every count but `storage_binds`, `uniform_pushes`, and `draw_calls` where a one-pass batch went past a push; the null sink. The port: every test, with its lines and hashes, unchanged.
- **Leaves out:**
  - Composing the matrices on the GPU from the frame's transforms, which would change their rounding against today's pixels.
  - Writing the rows on the worker that prepares the view: the presenter writes them, after `prepare`.
  - Merging draws with different values into one call: 7g.
  - Measuring GPU time.
  - The `gl` backend, as decided.
- **Proof:**
  - **`shaders_library`:** each mesh and particle shader's resources: mesh vertex shaders 1 storage buffer and no uniform buffer; with joints 3, or 4 with motion vectors; `mesh.frag` 1 storage buffer, `mesh_textured.frag` 1 sampler and 1 storage buffer, the combiner's 8 samplers and 1 storage buffer, each with no uniform buffer; particle vertex shaders 1 storage buffer and 1 uniform buffer. The check that mesh shaders have ESSL 310 goes, as they have no ESSL.
  - **`gpu_render`,** a new case, "gpu render: a batch past the old push limits is one call, each instance by its own values": the 64 x 64 target, one view, order-independent draws of one pooled quad mesh, each a square of its own on a grid by its own transform; an opaque white material with no combiner unless given. Counts as 7a's case works them, by hand from `draw_view`, the order being draws, draw calls, pipeline, buffer, texture and storage buffer bindings, and uniform pushes:

    | Frame | Counts | Pixels |
    |---|---|---|
    | (a) 200 draws on a 20 x 10 grid | 200 1 1 1 0 2 0 | every square's center white, the gaps black |
    | (b) (a) with `SL_RENDER_MOTION_VECTORS`, the renderer shut down and initialized again, presented twice, the grid moved one square right in the second | 200 1 1 1 0 2 0 | as (a), and each square's motion one square right |
    | (c) 40 lit combiner draws on an 8 x 5 grid, each tilted about x by its own angle, one directional light | 40 1 1 1 1 2 0 | each center as the same draw drawn alone, in order |
    | (d) 70 draws of a quad by one joint on a 10 x 7 grid, each by a joint transform of its own, with motion vectors | 70 1 1 1 0 2 0 | every square's center white |
    | (e) 70 combiner draws on a 10 x 7 grid with constant alpha 0.5 and `SL_BLEND_ALPHA`, opaque gray, over a clear of red | 70 4 4 1 1 2 0 | each center gray, its alpha 0.5 |

    (a) past 64 instances; (b) past 31; (c) past 32 lit, the eye rows in each instance's record and one light block; (d) past 28, the joint references in its records; (e) two passes keep today's calls, 64 instances and then 6, each call's first pass and then its second, which reads the constant alpha's block. The pixels are worked by hand, (c)'s against the same draws in recorded order, one call each; where the build counts or draws otherwise, the case and this spec are corrected together, with the reason. The file's existing cases, among them the particles', the blended draws', the lit, skinned and stretched ones, keep their readbacks, which hold the other paths to today's pixels.
  - **`gpu_render`:** in "draw counts in sl_render_stats", `uniform_pushes` is 0 in every frame and `storage_binds` 2 a view that draws; (b) and (c) are each one call; (i) all 0:

    | Frame | Counts |
    |---|---|
    | (a) | 4 4 1 1 0 2 0 |
    | (b) | 4 1 1 1 0 2 0 |
    | (c) | 65 1 1 1 0 2 0 |
    | (c) with motion vectors | 65 1 1 1 0 2 0 |
    | (d) | 3 3 1 2 0 2 0 |
    | (e) | 3 3 1 1 2 2 0 |
    | (f) | 3 3 2 2 0 4 0 |
    | (g) | 1 2 2 1 1 2 0 |
    | (i) | 0 0 0 0 0 0 0 |

    In "shared mesh buffers", each frame's `storage_binds` is 2 and `uniform_pushes` 0. The file's other cases and their readbacks are unchanged.
  - **`gpu_window`:** the window present adds `draws` 1, `draw_calls` 1, `pipeline_binds` 1, `buffer_binds` 1, `storage_binds` 2, the others 0.
  - **`gpu_render_budget`:** on the GPU sink, every present has 0 uniform pushes and 8 storage bindings, its four views drawing; before, 5,004 or 7,862 pushes in order and 452 or 890 order-independent.
  - **The port's measured runs** (`ac_port_measure`) pass as they are; their `pushes` fall to 0 and their `storage` is 2 a view drawn.
  - **The port's goldens** (`ac_port --goldens`, as `ac_port_goldens` runs it) written on lavapipe before this step and after it are the same, byte for byte. A difference is fixed in the shaders, not accepted.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside 7c's; and `gpu_render_budget`'s times beside 7c's in rendering.md, Cost.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink changes); ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - rendering.md, Shaders: the mesh and particle shaders' storage buffers, with no ESSL. GPU sink, Draws: the records, the table and the calls, the push limits kept only for two-pass batches. Frames, Cost: the budget's pushes, storage bindings and times. Skinning and Normal matrices: the limits gone but for two passes, the `gl` path for records as for skinning. Merging: per-draw values in storage buffers, done.
  - validation.md, Performance budgets: `gpu_render_budget` checks 0 pushes and 8 storage bindings a present.
  - roadmap.md: the 7d paragraph points here; "Steps 2a to 7d are specified", "Steps 7e to 10"; row 7d done.
  - The port's notes, Measured runs: the runs after 7d.

#### Step 7e: presents in flight and GPU time

- **Does:** the GPU sink puts a fence on every present and lets at most three be unfinished: a present whose third before it the GPU has not finished waits for it before encoding, and `sl_render_stats` counts those waits. The preparation worker's copies for a frame, its meshes' and its skin references', go in one command buffer and one submit. `sl_render_wait_gpu` waits until the GPU has finished every present and gives the latest's time from its submit, and a measured run calls it after each present, so `sl_measure_stats` gains each frame's GPU time.
- **Why:** after 7d the kit's preparation median in the port's measured runs rose from 0.068 to 0.090 ms, though 7d changed nothing the worker runs, and the reference's fell from 0.062 to 0.049 ms; the port's notes left both unexplained. Nothing measured the GPU's time, so neither 7d's cost on the GPU nor what 7f and 7g change there could be shown.
- **Found by prototypes** (timers in the renderer, the GPU sink and SDL 3.4.18's Vulkan backend, over the kit's and the reference's `--measure --ticks 4100` runs on the port's notes' host, an RTX 3090; never committed):
  - **The cause.** Nothing bounds the presents the GPU has not finished in a run without a window, and the measured runs present faster than the GPU draws: the command buffers SDL_GPU had submitted and not yet cleaned up grew to about 300 in a run after 7d, against 100 to 150 after 7c. Each submit on SDL_GPU's Vulkan backend checks the fence of every one of them to clean up those finished, so the worker's two submits a frame, its frame meshes' copy and its skin references', took about 6 and 4 µs more after 7d than after 7c, in runs of the two taken in turn. One submit for both, without a bound, took 20 to 29 µs, about as long as the two.
  - **Why 7d grew it.** Waiting for each present's fence as soon as it was submitted gave the present's GPU time: the kit's median was 0.60 and 0.61 ms in two runs after 7c, and 0.68 and 0.70 ms after 7d; the reference's 0.56 and 0.57 ms, and 0.63 and 0.64 ms. The GPU drew each present about a tenth slower, the combiner's fragment shader reading its values from the records, so more presents queued.
  - **The bound.** With a fence on every present, a present waiting while the second or the third before it was unfinished, and the worker's copies in one submit, that submit took 8 to 9 µs, and the kit's preparation median was 0.061 to 0.066 ms, against 0.078 to 0.081 ms for 7d in the same session; 7c's runs had measured 0.066 to 0.069 ms. A run's presents waited 903 and 967 times with three in flight, 1,042 and 1,046 with two, 0.65 to 0.84 ms each on average; the preparation's times were the same.
- **Settled here:**
  - **Presents in flight.** The sink keeps the fences of its last three presents, each with its number and the time its submit returned, where it keeps one today. A present first goes over them oldest first. A finished one advances the number of the last present the GPU finished (`completed_`, which frees destroyed meshes' ranges, [rendering.md](rendering.md) Meshes) and is released at the next present, as the one fence is today, since SDL_GPU cleans up a finished command buffer only at a later submit. The oldest, the third present before this one, when unfinished, is waited for, the wait counted in `gpu_waits` and its time in `gpu_wait_ns`; at the first later one unfinished the check stops, the GPU finishing them in order. The present then encodes and submits with a fence in the oldest's place; one that cannot submit leaves the place empty. So at most two presents are unfinished while one encodes, and three once it submits. A present whose wait fails is not drawn, as one that cannot begin its frame, and the fence stays for the next present to wait for. A window's present waits for its swapchain's frames in flight in `SDL_WaitAndAcquireGPUSwapchainTexture`, two, since the sink keeps SDL_GPU's default, so with a window the third present before is always finished and the bound never waits, keeping the pacing 7c kept by waiting on no fence; it bounds the runs without one: headless runs, tests and captures.
  - **The worker's copies.** `prepare` begins one command buffer and one copy pass at the first of the frame meshes' and skin references' copies that has something to copy, records both into it, and ends and submits it after the second. A frame with neither submits nothing. When the submit fails, both are left undrawn, each logged once with its warning as today.
  - **`sl_render_stats`** gains, after `uniform_pushes`: `gpu_waits`, presents that waited for the GPU because three before them were unfinished, and `gpu_wait_ns`, how long they waited. Both 0 on the null sink.
  - **`sl_render_wait_gpu(uint64_t* gpu_ns)`,** in `render.h`: waits until the GPU has finished every present submitted. `gpu_ns`, when not null, receives the time from the latest present's submit returning to the end of the wait, on the host's monotonic clock, or 0 before the first present: that present's GPU time when nothing else ran on the GPU, as in measured runs. It counts in neither `gpu_waits` nor `gpu_wait_ns`, and leaves the fences to the presents, which find them finished and release them as any other. `SL_ERROR_UNSUPPORTED` on the null sink, `SL_ERROR_NOT_INITIALIZED` while stopped, `SL_ERROR_IO` when the wait fails, with `gpu_ns` 0. Main thread.
  - **Measured runs.** `sl_measure_serve` hands each frame back as it does today, then calls `sl_render_wait_gpu` while the game makes the next, and keeps its time as the frame's `gpu`; `sl_measure_stats` gains `gpu` after `present`. So the game's work overlaps the GPU's as before, a present begins only once the GPU has finished the last, and none waits in `sl_render_present`. A frame's `gpu` holds what is left of the copies the worker submitted for it as well as its present. The present's own time leaves out `gpu_wait_ns` as well as `present_wait_ns`. A failed wait fails the run as a failed present does: `sl_measure_serve` returns its error, and the game's next `sl_measure_frame` too. (Corrected when built: the wait raises the CPU's times on the port's notes' host. In the kit's runs with and without it taken in turn, the game's median was 0.45 to 0.47 ms against 0.39 to 0.41 ms, the preparation's 0.071 to 0.079 ms against 0.062 to 0.066 ms, and the present's 0.134 to 0.145 ms against 0.119 to 0.124 ms; the main thread sleeps in the wait, so the host's cores most likely run slower after idling. The runs from 7e on compare with 7d's only through such runs, which the port's notes give.)
  - **`gpu_render_budget`.** Its present row leaves out `gpu_wait_ns` as well, and each run prints the presents that waited for the GPU and how long.
  - **The counts.** Unchanged: the waits add no draw, binding or push.
- **Files:** `include/sonar/render.h`; `include/sonar/measure.h`; `src/core/render/sink.hpp`, `gpu_sink.cpp`, `render.hpp`, `renderer.cpp` and `render_api.cpp` (Corrected when built: `renderer.cpp` is unchanged, the sink's counts reaching `sl_render_stats` as the others do); `src/core/measure.cpp`; `tests/gpu/render_test.cpp`; `tests/gpu/measure_test.cpp`; `tests/unit/core/render_test.cpp`; `tests/synthetic/render_budget_test.cpp`; the docs below. The port's `port/adapter/main.c`, `port/tests/measure_test.cmake` and `port/NOTES.md`.
- **Behavior kept:** every frame hash, pixel, readback and golden; every count; the null sink; a window's pacing. The port: every test, with its lines and hashes, unchanged but the measure line, which gains the GPU time.
- **Leaves out:**
  - GPU time without waiting, by timestamps or fence intervals, and the windows' frame records' `gpu_ns`, which stay 0: dynamic resolution's ([rendering.md](rendering.md), Dynamic resolution).
  - The overlay's Statistics page showing the GPU waits: as in 7a, no test could check its text.
  - A bound set per device, or from a window's frames in flight.
  - The copies the game thread submits as it creates meshes and textures, each its own: they run once a resource, not once a frame.
  - The combiner's cost on the GPU: 7f.
- **Proof:**
  - **`gpu_render`,** a new case, "gpu render: at most three presents in flight, and waiting for the GPU":
    - before any present, `sl_render_wait_gpu` gives `SL_OK` and 0, and takes a null `gpu_ns`;
    - after one present of a view's clear, it gives `SL_OK`, and the target reads back as that clear;
    - after a wait, three presents back to back add nothing to `gpu_waits` or `gpu_wait_ns`;
    - after a wait, 30 presents back to back of a frame heavy for the GPU, 16 quads over the whole target blended at render scale 8, add at most 27 to `gpu_waits`, and to `gpu_wait_ns` only with a wait; after another wait the target reads back as the last present. The case prints the waits: whether any present waits depends on the device, so the bound itself shows only where the GPU is the slower.
  - **`gpu_measure`:** in "each frame presented once, timed and counted", `gpu` counts 10 frames with a total above 0, and the run adds nothing to `gpu_waits`.
  - **`core_render`:** `sl_render_wait_gpu` gives `SL_ERROR_NOT_INITIALIZED` while stopped and `SL_ERROR_UNSUPPORTED` on the null sink, whose `gpu_waits` and `gpu_wait_ns` stay 0.
  - **`gpu_render_budget`:** passes as it is, its present row without the GPU's waits, and prints them.
  - **The port's measured runs** (`ac_port_measure`) pass with the GPU time in the measure line's pattern, kept out of the lines compared between runs as the other times are.
  - **The port's goldens** written on lavapipe before this step and after it are the same, byte for byte.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside 7d's, with their GPU time; and `gpu_render_budget`'s times beside 7d's in rendering.md, Cost.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink changes); ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - rendering.md, SDL_GPU gaps: measured runs time a present's GPU work by waiting for its fence. GPU sink, Meshes: a fence on every present, at most three unfinished, the oldest waited for. Frames, Cost: the worker's one submit, `gpu_waits` and `gpu_wait_ns`, which the overlay does not show, and the budget's times and waits.
  - validation.md, Performance budgets: `gpu_render_budget`'s present row without the GPU's waits, and the waits printed; Measured runs: four times, the GPU's waited for after each present.
  - `render.h`: `sl_render_present` may wait for the GPU, and the stats' and `sl_render_wait_gpu`'s comments. `measure.h`: the `gpu` time.
  - roadmap.md: the 7e paragraph points here; "Steps 2a to 7e are specified", "Steps 7f to 10"; row 7e done.
  - The port's notes, Measured runs: the merging steps measured against the baseline, 7c to 7g; the runs after 7e, the measure line's GPU time, and what the preparation's rise after 7d was.

#### Step 7f: the combiner's GPU cost

- **Does:** the combiner's fragment shader indexes its arrays only with constants. Each stage's and each indirect lookup's coordinates are worked out where they are sampled, with their gradients, instead of all eight sets ahead of the stages into arrays read at the stage's index; the registers and the lookups, which a stage reads or writes at an index known only when it runs, are found by comparing that index with each in turn. Every variant of the shader, the early-depth, depth-writing, motion and multisample ones, includes it.
- **Why:** 7e's measured runs time the GPU: a frame took it 0.88 ms in the kit's runs and 0.67 ms in the reference's (the port's notes, Measured runs), against 0.14 ms of the present's own work on the CPU. The runs after 7d found nearly all of that in the combiner's draws. The shader kept eight coordinate sets and their gradients, four registers and four lookups in arrays, read and written at indices the stages give in a loop of up to 16; a GPU's compiler may keep an array indexed so in memory rather than in registers.
- **Found by prototypes** (fences waited for after each present, over the kit's `--measure --ticks 4100` run on the port's notes' host, an RTX 3090, at render scale 4, and 7e's measured runs at the port's scale; never committed):
  - **Where the time goes.** At render scale 4 a present took the GPU a median of 7.7 ms after 7d; with the combiner's draws left out, 0.12 ms, the same as with every draw left out; with the other draws left out, 7.7 ms.
  - **Constant indices.** The shader as settled below took 2.3 to 2.4 ms at render scale 4, against 7.9 to 8.2 ms in runs of the two taken in turn. Sampling each stage's lookup again where the stage reads it, instead of each lookup once ahead of the stages, took 2.3 to 2.4 ms as well.
  - **At the port's scale.** In 7e's measured runs, three of each taken in turn, the kit's frames took the GPU a median of 0.28 to 0.29 ms, against 0.78 to 0.80 ms, and the reference's 0.27 to 0.29 ms, against 0.61 to 0.63 ms. The kit's game time fell from 0.44 to 0.45 ms to 0.36 to 0.38 ms with it, its main thread waiting less for the GPU (7e's correction, Measured runs).
  - **The vertex shader.** The combiner's generators read arrays at indices known only when they run too: an emboss generator's earlier result, a set of texture coordinates and a color. The same change there took 0.276 to 0.290 ms a frame in six of the kit's runs, against 0.273 to 0.290 ms without it in six taken in turn: nothing.
- **Settled here:**
  - **The coordinates.** `coords(input, n)` takes set n of the fragment's eight by a switch on n, and gives what today's array holds: 0 for a set the mesh lacks, and a projected set divided by its q unless q is 0. Each indirect lookup and each stage calls it for the coordinates it samples and takes their gradients with `ddx` and `ddy` there, scaled as today. Those calls run in branches on the draw's values alone, the stage count, the lookup count and the stage's texture and lookup, and a quad's fragments are one primitive's, so of one draw: the branches are the same across a quad, as the gradients need, and the gradients are today's.
  - **The registers.** A read of register n starts from register 0 and takes each of registers 1 to 3 whose index equals n; a stage's write compares its color and alpha destinations with each index and writes the registers they equal.
  - **The lookups.** Each is sampled once a fragment ahead of the stages, as today, into an array; a stage takes its lookup by comparing with each index in the same way.
  - **Kept as they are:** reads of a vector's component at an index known only when the shader runs, such as a coordinate set's span and a texture's size, which are not arrays; the stage loop; the arithmetic; the vertex shader.
- **Files:** `shaders/mesh_combiner.frag.hlsl`; the docs below. The port's `port/NOTES.md`.
- **Behavior kept:** every pixel, frame hash, readback and golden; every count; the CPU's work, the shader running only on the GPU.
- **Leaves out:**
  - The vertex shader's generators: the same change measured nothing.
  - Baked or specialized combiner shaders ([rendering.md](rendering.md), Shaders), and any other cut of the combiner's GPU time.
  - `gpu_render_budget`'s times: it times the CPU, and none of its presents waits for the GPU.
- **Proof:**
  - **`sl-shader-cross`** compiles every variant of the shader to SPIR-V, MSL, GLSL and ESSL in the build, as before.
  - **`gpu_scenes`** passes as it is on the default device: the combiner's scenes, `combiner_arithmetic` to `combiner_lighting`, each the same as its golden with no tolerance. So does every other `gpu` test.
  - **The port's goldens** written on lavapipe before this step and after it are the same, byte for byte; its `ctest` passes with none skipped.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside 7e's: the GPU's time a frame falls.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (a GPU sink shader changes); ci-clang with 0 warnings; clang-format.
- **Docs:**
  - rendering.md, Shaders: the ubershader runs from its draw's fragment block in the present's records, where 7d moved it, not fragment uniform buffer 0, and indexes its arrays only with constants. Classic materials: the GPU sink reads a combiner draw's generators, blended matrices and lighting from its generate and light blocks in the records, which it pushed before 7d. Frames, Cost: the GPU's time a frame in the port's runs, before and after.
  - roadmap.md: the 7f paragraph points here; "Steps 2a to 7f are specified", "Steps 7g to 10"; row 7f done.
  - The port's notes, Measured runs: the runs after 7f.

#### Step 7g: indirect draws

- **Does:** the GPU sink draws each run of consecutive calls in a view that bind nothing the run's first does not, the same pipeline, vertex and index buffers and textures, by one indirect call: draws in recorded order as well as batched ones, in their order. The calls' arguments go in the present's records after the table. `gpu::Device` gains `draw_indirect` and `draw_indexed_indirect`, and `draw_calls` counts an indirect call once.
- **Why:** the row asks for `draw_calls` to fall with every hash and pixel kept. After 7c and 7d a call that binds nothing new differs from the one before it only in its arguments, its first index or vertex, its instances and its first table entry, which an indirect call reads from a buffer. The port's measured runs encode 161.5 calls a present in the kit's runs and 150.2 in the reference's, every draw in recorded order, and 7a's prototype found about a third of the port's draws with the same pipeline and textures as the draw before them.
- **Found by a prototype** (the sink as settled below, over 7b's runs on the port's notes' host, an RTX 3090, and `gpu_render_budget`; never committed):
  - **The calls.** The kit's calls a present fell from 161.5 to 119.6 (571,399 to 423,135 over 3539 presents) and the reference's from 150.2 to 111.9 (531,603 to 395,937). Every other count was the same.
  - **The port's times.** In runs of the two builds taken in turn, three each with a load average of 5 from other work, the kit's medians were 0.111 ms of present against 0.111 ms, 0.272 ms of GPU against 0.278 ms, 0.390 ms of game against 0.395 ms and 0.059 ms of preparation against 0.064 ms; the reference's present was 0.147 ms against 0.139 ms and its GPU 0.268 ms against 0.263 ms. About 42 fewer calls a present change nothing the runs resolve.
  - **The budget.** `gpu_render_budget`'s presents took 4 calls each, one a view, in order and order-independent, against 5,000 and 448. The present's own work, the median of three runs, was 0.398 ms against 0.439 ms in order and 0.703 ms against 0.742 ms with classic materials, and order-independent 0.309 ms against 0.313 ms and 0.391 ms against 0.396 ms: about 8 ns a call, so the port's 42 a present come to about 0.3 µs.
  - **Pixels.** Every `gpu_render` readback was the same on the default device.
- **Settled here:**
  - **The device calls.** `gpu/types.hpp` gains a draw's arguments as `draw` and `draw_indexed` take them, and `gpu/device.hpp` the calls that read them from a buffer:
    ```cpp
    // An indirect draw's arguments, as draw() and draw_indexed() take them.
    struct IndirectDraw {
        uint32_t vertices, instances, first_vertex, first_instance;
    };
    struct IndexedIndirectDraw {
        uint32_t indices, instances, first_index;
        int32_t vertex_offset;
        uint32_t first_instance;
    };

    // count draws whose arguments are in buffer, made with buffer_indirect, one after another from offset, a
    // multiple of 4: an IndirectDraw or an IndexedIndirectDraw each, drawn in that order.
    virtual void draw_indirect(RenderPass* pass, Buffer* buffer, uint32_t offset, uint32_t count) = 0;
    virtual void draw_indexed_indirect(RenderPass* pass, Buffer* buffer, uint32_t offset, uint32_t count) = 0;
    ```
    The SDL_GPU device calls `SDL_DrawGPUPrimitivesIndirect` and `SDL_DrawGPUIndexedPrimitivesIndirect`, and asserts that the two structures have the sizes of `SDL_GPUIndirectDrawCommand` and `SDL_GPUIndexedIndirectDrawCommand`, whose fields they list in the same order.
  - **Order on each backend** (SDL 3.4.18, the version the build fetches). On Vulkan, SDL_GPU records one `vkCmdDrawIndirect` or `vkCmdDrawIndexedIndirect` of `count` draws, 16 or 20 bytes apart, when the device has `multiDrawIndirect`, and otherwise one a draw, in order; the Vulkan specification's primitive order takes an indirect call's draws from lower addresses to higher, then each draw's instances in order, as the Decided items say. On D3D12 it records one `ExecuteIndirect`, which the D3D12 specification defines by pseudocode running the commands one after another from the first, each as the call it stands for, with argument offsets a multiple of 4. On Metal it draws each command by its own call at its offset, in order. So on every backend a call's draws run in the order they are written, and blending, depth and the alpha test see them as they would as separate calls.
  - **What a command needs of the device.** A draw past the first instance needs Vulkan's `drawIndirectFirstInstance`, which SDL_GPU requires of a device by default (`SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN`), and the sink keeps that default, as it does for the instance-rate table today. SDL_GPU does not check Vulkan's `maxDrawIndirectCount`, which is at least 65,535 on a device with `multiDrawIndirect`, so a run holds at most 65,535 calls.
  - **Runs.** `write_view` ends by going over the view's calls in order. A run starts at a call and takes each next call that, compared with the run's first:
    - is not a particle draw, nor is the first: each pushes its own rows;
    - has the same pipeline for its pass;
    - binds the same vertex buffer at the same offset, with the same `vertex_blend`, and for a frame mesh that blends with its previous frame's vertices, the same mesh, whose previous vertices are bound beside it;
    - is indexed with the same index buffer, offset and index size, or unindexed as the first is;
    - binds no textures as the first does not, or the same sampler set, or a set of the same textures and samplers (`SamplerSet`'s `==`).

    A run ends at the first call that does not, at the view's last call, or at 65,535 calls. A two-pass batch's calls alternate pipelines, so they are never in one run; a draw drawn alone after its batch, its values blending, may share a run with its neighbors.
  - **The commands.** A run of two or more calls is one indirect call; a run of one is drawn directly, as today. `RecordCall` gains `run`, the calls its indirect call draws from it (1: drawn directly), and `command`, the byte offset of its run's first command in the records' commands. `Records` gains the commands, an `IndexedIndirectDraw` or an `IndirectDraw` for each call of a run, each with the arguments `draw_view` passes `draw_indexed` or `draw` for it today: the batch's elements, the call's instances, the batch's first index plus the mesh's first index with the mesh's first vertex as the vertex offset, or the batch's first vertex plus the mesh's, and the call's first table entry as the first instance. `upload_records` copies them after the table, whose end is a multiple of 8 bytes, and they count toward the records' 128 MiB. The records' buffer is made with `buffer_indirect` beside its other uses; SDL_GPU's barriers after the copy pass cover indirect reads with vertex and storage reads.
  - **Drawing.** `draw_view` encodes a run's first call as today, binding what it binds, then calls `draw_indirect` or `draw_indexed_indirect` for the run's calls from the commands' offset in the buffer plus its `command`, and skips the run's other calls, which would bind nothing.
  - **The 2D layer's views** are written and drawn by the same functions, so their runs are drawn the same way.
  - **The counts.** `draw_calls` counts each indirect call once, as a draw command. Draws, bindings and pushes are unchanged: a run's later calls bind and push nothing.
- **Files:** `src/gpu/include/gpu/types.hpp` and `device.hpp`; `src/gpu/sdlgpu/sdlgpu_device.cpp`; `src/core/render/gpu_sink.cpp`; `include/sonar/render.h`; `tests/gpu/device_test.cpp`; `tests/gpu/render_test.cpp`; `tests/synthetic/render_budget_test.cpp`; the docs below. The port's `port/NOTES.md`.
- **Behavior kept:** every frame hash, pixel, readback and golden; every count but `draw_calls`; the null sink. In `gpu_render`'s "draw counts in sl_render_stats", (a) and (h) are 4 1 1 1 0 2 0, were 4 4 1 1 0 2 0; (d) 3 1 1 2 0 2 0, was 3 3; (e) 3 2 1 1 2 2 0, T1's two draws in one call; and (f) 3 2 2 2 0 4 0, the first view's two in one call. In "shared mesh buffers", (a) is 3 1 1 2 0 2 0 and (c) 2 1 1 1 0 2 0, were 3 3 and 2 2. The file's other counts and readbacks, and `gpu_window`'s counts, are unchanged. The port: every test, with its lines and hashes, unchanged but the measured runs' calls.
- **Leaves out:**
  - Runs across views: each view sets its viewport and scissor and binds its records at its first call.
  - Particle draws, which push their rows; drawing them indirectly would put those rows in the table.
  - Frame meshes of different ids in one run: each binds its own previous frame's vertices, and sharing a binding would mean placing a frame's meshes by stride in its buffer, as 7c left out.
  - Draws with different textures in one call, by texture arrays or bindless textures: a later option ([rendering.md](rendering.md), Merging).
  - Counts written by the GPU, culling on the GPU and encoding views on workers.
  - Marking emu64's draws order-independent, and the `gl` backend, as decided.
- **Proof:**
  - **`gpu_device`,** a new case, "gpu: indirect draws": the triangle case's pipeline and 32 x 32 target, one vertex buffer of four triangles, one in each quadrant, red, green, blue and white, and an index buffer of indices 0, 1 and 2. A buffer made with `buffer_indirect` holds two `IndirectDraw`s at offset 0, of vertices 0 to 2 and 3 to 5, and two `IndexedIndirectDraw`s at offset 32, of the three indices at vertex offsets 6 and 9. `draw_indirect` of 2 at offset 0 and `draw_indexed_indirect` of 2 at offset 32 draw them in one pass: each triangle's center reads its color, and the target's center the clear.
  - **`gpu_render`,** a new case, "gpu render: indirect draws": the 64 x 64 target, one view, draws in recorded order unless given; `squares` meshes, positions only, indexed with 16-bit indices unless given, each square at the left, middle or right as in "shared mesh buffers"; an opaque material with no combiner, which keeps fragments at equal depth (`SL_DEPTH_LEQUAL`); draws with no transforms unless given. Counts as 7a's case works them, by hand from `write_view` and `draw_view`, the order being draws, draw calls, pipeline, buffer, texture and storage buffer bindings, and uniform pushes:

    | Frame | Counts | Pixels |
    |---|---|---|
    | (a) P, squares at the left, middle and right, red; Q, at the middle and right, green; R, at the right, blue | 3 1 1 2 0 2 0 | the left red, the middle green, the right blue, the gaps black |
    | (b) P red, P red, Q green blended additively (`SL_BLEND_ADD`), R blue, R blue | 5 3 3 2 0 2 0 | the left red, the middle yellow, the right blue |
    | (c) indexed A at the left, unindexed E at the middle, indexed B at the right | 3 3 1 2 0 2 0 | the three centers white |
    | (d) one particle set of one particle, drawn twice | 2 2 1 1 0 2 2 | the particle white |
    | (e) unindexed frame meshes F at the left, F again, then G at the right | 3 2 1 2 0 2 0 | F's and G's centers white |
    | (f) order-independent, unindexed: A, a square at the left, three times by transforms to the left, middle and right; B, one at the top left, twice by transforms to the left and right | 5 1 1 1 0 2 0 | A's three centers and B's two white, the top's middle black |
    | (g) the renderer started again with `max_draws` 65,537: A 65,535 times, then B and C | 65537 2 1 2 0 2 0 | the three centers white |

    (a) one call of three commands, each drawing its own record by its first instance, in order, each square over the one before; (b) runs broken by the blended draw's pipeline, the blend between them in order; (c) runs of one, indexed and unindexed calls never sharing one; (d) particles never in a run, each pushing its rows; (e) one frame mesh's draws in one run, another frame mesh's not; (f) the two batches in one call of two commands, of 3 and 2 instances; (g) a run ended at 65,535 calls, the next run's commands after them. Where the build counts otherwise, the case and this spec are corrected together, with the reason.
  - **`gpu_render`:** the counts in Behavior kept; every other case and readback unchanged.
  - **`gpu_render_budget`:** on the GPU sink, every present has 4 draw calls, one a view, in order and order-independent, with either kind of material: a view's draws share one pipeline, the vertex and index buffers and, with classic materials, one texture. Before, 5,000 in order and 448 order-independent.
  - **The port's measured runs** (`ac_port_measure`) pass as they are; their calls fall.
  - **The port's goldens** written on lavapipe before this step and after it are the same, byte for byte.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside 7f's; and `gpu_render_budget`'s times beside those before in rendering.md, Cost.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink and the device change); ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - rendering.md, GPU sink, Draws: runs of calls drawn by one indirect call, what a run needs, and the commands after the table. Frames, Cost: indirect draws in place, encoding views on workers still to come; the budget's draw calls and times. Merging: neighbors with one pipeline and textures, in recorded order or batched, are one indirect call, each backend drawing its draws in order, so draws whose order matters keep it.
  - capabilities.md, GPU-driven rendering, Batching: draws whose order matters share indirect draws too, in their order.
  - `render.h`: `draw_calls` counts an indirect call once.
  - validation.md, Performance budgets: `gpu_render_budget` checks 4 draw calls a present.
  - roadmap.md: the 7g paragraph points here; "Steps 2a to 7g are specified", "Steps 8 to 10"; row 7g done.
  - The port's notes, Measured runs: the runs after 7g, and the measured test's calls on lavapipe.

#### Step 7h: uploads in the present's command buffer

- **Does:** the GPU sink stops copying each new texture and retained mesh to the GPU as the game thread creates it, through a transfer buffer and a submit of its own. It stages their bytes in memory instead, and the next command buffer the main thread records, the present's or else a window's, copies them all first, through one transfer buffer it keeps.
- **Why:** after 7g the kit's longest tick in the port's measured runs takes the game 21 to 23 ms, against a median of 0.4 ms, longer than a frame at 60 Hz. The ticks that load a scene create up to 142 textures and meshes. Today each makes a transfer buffer, maps it and submits its copy, and every submit on SDL_GPU's Vulkan backend checks the command buffers it has not cleaned up (7e). The reference's GX front end creates its meshes every frame, about 526 KB a frame, so the copies run on its game thread every tick.
- **Found by a prototype** (the sink as settled below, over 7b's runs on the port's notes' host, an RTX 3090; never committed):
  - **The copies.**
    - In the kit's run, 126 of 3539 presents had copies to record: 678 in all, 1.79 MB. The largest, the town's load, was 142 copies of 643 KB.
    - In the reference's run, every present had copies: 7,348 in all, 526 KB a present on average and at most 1.09 MB.
  - **The kit's times.** In runs of the two builds taken in turn, three each:
    - The longest tick took the game 3.1 to 3.9 ms, against 20.7 to 23.4 ms.
    - The game's median was 0.38 to 0.47 ms, against 0.38 to 0.48 ms.
    - The present's median was 0.095 to 0.107 ms, against 0.097 to 0.107 ms.
    - The GPU's median was 0.180 to 0.188 ms, against 0.170 to 0.184 ms.
  - **The reference's times.** In the same runs:
    - The game's median fell from 2.06 to 2.16 ms to 1.76 to 1.80 ms, and its longest tick from 10.4 to 15.6 ms to 9.2 to 9.5 ms.
    - The present's median rose from 0.179 to 0.195 ms to 0.204 to 0.222 ms, and the GPU's from 0.206 to 0.213 ms to 0.290 to 0.302 ms. The copies are now part of the present's command buffer and are timed with it.
  - **What is left.** The kit's longest ticks still take 3 to 4 ms. That time is not broken down here. Creating each texture and shared buffer on the device stays on the game thread.
- **Settled here:**
  - **Staging.** `mesh_created` and `texture_created` write the resource's bytes into one array the sink keeps, under a mutex, instead of a transfer buffer of their own.
    - Each resource starts at a multiple of 16 bytes (`level_alignment`). A texture's levels each start at such a multiple within it.
    - A texture's levels are converted as today: RGB565 and BC1 to RGBA8 where the device cannot sample them. A copy target without data is zeros.
    - A mesh's vertices and indices are followed by zeros to the end of their ranges, as today.
    - Each copy is listed with its offset in the array and its resource's handle id. A texture level's copy names the texture, the level and its size; a buffer range's copy names the shared buffer, the offset and the size.
    - The sink's own white texture is staged the same way when the sink starts, with id 0.
  - **A resource that cannot be staged.** When the array cannot grow, past 4 GiB staged and not yet submitted or out of memory, the texture or mesh is reported as one that cannot be made is today: the texture's draws are drawn untextured, and the mesh's draw nothing.
  - **Destroying.**
    - `mesh_destroyed` and `texture_destroyed` drop the resource's staged copies. Their bytes go when the copies before or around them are recorded and submitted.
    - A copy already recorded in a command buffer not yet submitted stays in it. SDL_GPU keeps the texture or buffer until the GPU has finished with it.
    - A destroyed mesh's ranges are reused only after the presents that could draw it, as today (Meshes), so no copy recorded for the old mesh can land in a new mesh's range.
  - **Recording.** At the start of its command buffer, before rescaled copy targets and the views, the present records every staged copy in one copy pass:
    - It copies the array into the kept transfer buffer, mapped with cycling so it never waits for the GPU to finish copies recorded earlier.
    - It then copies each texture level or buffer range from its offset, without cycling the textures or the shared buffers, as today.
    - The kept transfer buffer is made at 1 MiB when copies are first recorded, and grows by powers of two up to 4 MiB as the copies need. Copies of more bytes go through a transfer buffer of their own, released once they are recorded.
    - SDL_GPU's barriers after a copy pass come before any pass that reads what it copied, as for the records.
  - **After the submit.**
    - Once the present's command buffer is submitted, the copies it recorded leave the array. Those staged while it recorded move to the front, their bytes with them.
    - When it is not submitted, every copy stays staged for the next command buffer.
    - When the array is empty after it held more than 4 MiB, its memory is freed. A load's burst is not kept for the rest of the run.
  - **Copies that cannot be recorded.** When the transfer buffer cannot be made or mapped, or the copy pass cannot begin, the present is not drawn, as one that cannot begin its frame, and is logged once. The copies stay staged for the next present. Before, only the resource whose own copy failed was reported, and its draws were drawn untextured or not drawn at all.
  - **Windows.** A window's present draws the 2D layer of the last frame presented. If that present was not drawn, the layer's resources may still be staged.
    - Before the layer's views, `draw_layer` records the staged copies in the window's command buffer the same way. If it cannot, the layer is not drawn.
    - `SwapchainOverlay` gains `submitted(bool)`, which `SwapchainTarget` calls once it has submitted a command buffer it called `draw_over` with. The sink then does as after its own present's submit.
  - **Threads.**
    - The game thread stages and drops copies; the main thread records them and removes them after the submit.
    - A frame is submitted after the textures and meshes it draws are created, and it is presented after its submit, so the present that draws a resource records its copies, or a present before it did.
  - **Memory.** The kept transfer buffer is at most 4 MiB, and SDL_GPU, cycling it, keeps one more for each command buffer holding copies the GPU has not finished. The array holds what is made between two command buffers.
  - **The counts.** Unchanged: the copies add no draw, binding or push.
- **Files:** `src/core/render/gpu_sink.cpp`; `src/core/runtime/swapchain_target.hpp` and `swapchain_target.cpp`; `tests/gpu/render_test.cpp`; the docs below. The port's `port/NOTES.md`.
- **Behavior kept:** every frame hash, pixel, readback and golden; every count; the null sink. A texture or mesh made before a frame's submit draws in that frame's present, as it does today. The port: every test, with its lines and hashes, unchanged.
- **Leaves out:**
  - Creating textures and shared buffers on the device, which stays on the game thread.
  - Spreading a load's copies over several presents, or recording them in the preparation worker's command buffer.
  - Shrinking the kept transfer buffer once it has grown.
  - Drawing a present whose copies cannot be recorded. Presents are not drawn until the copies can be recorded.
  - A test of copies that cannot be recorded, and of a window recording copies after a present that was not drawn: both need a device that fails on demand.
  - The overlay's renderer's uploads, and the worker's copies of frame meshes and skin references, each in its own command buffer as today.
- **Proof:**
  - **`gpu_render`,** a new case, "gpu render: new textures and meshes are copied to the GPU by the next present". The 64 x 64 target and one view draw eight textured strips across it, each strip 8 pixels wide with texture coordinates 0 to 1 and an opaque material with no combiner, its texture a single color, RGBA8:
    - (a) Eight strips and eight 2 x 2 textures of eight colors are made in turn. A texture and a mesh are made and released between the fourth and the fifth. After one present, each strip's center reads its color, and the area above the strips reads black.
    - (b) Strips 0 and 1 get new textures: 1024 x 1024 texels, 4 MiB, more than the kept transfer buffer holds, and 2 x 2. The six other strips keep theirs. After one present, each strip reads its color.
    - (c) 100 rounds of a texture made, drawn by strip 0 and released. Each round's present reads its own color.
    - (d) A thread makes 400 textures of 2, 3 and 4 texels a side, keeping the last of each color, while the main thread presents. Textures staged while a present records must wait for the next. Then one present draws the eight kept, and each strip reads its color.
  - **Every other `gpu` test** passes as it is, `gpu_window`'s windows and 2D layer among them, with every readback unchanged.
  - **The port's goldens** written on lavapipe before this step and after it are the same, byte for byte. The port's `ctest` passes against the new library, with the disc, Dolphin and lavapipe, and none skipped.
  - **Measured:** 7b's baseline runs again, the kit's and the reference's, three each, on the default device, in the port's notes beside 7g's. The kit's longest tick falls.
  - **Gates:** dev `check-tests`; `gpu` and `asan-gpu` (the GPU sink changes); ci-clang with 0 warnings; clang-format.
- **Docs:**
  - rendering.md, GPU sink:
    - Meshes and Textures: copied at the start of the next command buffer through one kept transfer buffer, and what happens when the copies cannot be recorded.
    - 2D layer: a window's present records copies left by a present that was not drawn. (Corrected when built: the 2D layer's entry, not the overlay's, says what a window's present draws first.)
    - Frames, Cost: the game thread's copies moved to the present, and the measured times.
  - roadmap.md: the 7h paragraph points here; "Steps 2a to 7h are specified"; row 7h done.
  - The port's notes, Measured runs: the runs after 7h.

#### Steps 9a to 9f: presentation

Step 9 was one row, "presentation on: interpolation, resolution and widescreen, menu scaling, upscaling", proved by the frame-rate sweep at 144 Hz and 360 Hz, zero unexplained snaps, goldens at each feature's tier, and window resizes from 4:3 to 16:9 and 21:9 during a replay. Nothing presents a port's frames at a display's rate without a window, and nothing counts its snaps, so neither the sweep nor the snaps could be shown. No step has made input replays, which the sweep and the resizes run on. Each feature has a proof of its own. The step is six, in this order, each specified in a document change of its own before it starts: measuring presents at a display's rate (9a), the identity and marks that the measurement calls for (9b), resolution and widescreen (9c), menu and HUD scaling (9d), upscaling (9e), and input replays (9f).

A prototype presented each frame of the port's measured run (7b's, ticks 557 to 4100, 3539 frames) four times, at alphas 0.25, 0.5, 0.75 and 1, and counted what each present resolved. It found:

- **Nearly every frame was held.** 14,144 of the 14,156 presents showed alpha 1. A frame's time was stamped at its begin. The presenter holds the latest frame at alpha 1 once a tick has begun since that time. Animal Crossing begins each frame in one tick and submits it in the next: `JW_BeginFrame` begins the port's frame (`ac_frame_begin`) and then waits for the retrace in `JFWDisplay::beginRender`, which begins the next tick, before the game draws. So by its submit a tick had begun since every frame's time. The 12 presents not held were those of 3 frames begun and submitted in one tick. With the time stamped at submit, no present was held. A window presenting at the clock's alpha would have shown the game at 60 Hz at any display rate, and so would any game that begins its frame before its retrace wait.
- **The snaps.** The 3539 pairs resolved 1,034,338 transforms. 210,943 of them, 20.4%, had no id and matched nothing. Of those with ids:

  | Cause | Transforms |
  |---|---|
  | none (blended) | 807,889 |
  | unmatched (new) | 1,735 |
  | rotation | 3,672 |
  | auto-cut | 10,006 |
  | gap (the first pair) | 93 |

  Nothing was marked, no id was used twice, and the snap distance is off, so no transform snapped by distance. Only the library's checks found 13,678 of the snaps.
- **The weather.** 99.5% of the rotation snaps were the weather's (`mAc_PROFILE_WEATHER`, actor 55). Its particles, drawn from its translucent list, take about 55 ordinals in draw order, so as particles come and go each ordinal moves to another particle. The weather also made all 215 detected cuts, 10,006 snaps, in view 4, its own perspective view with the main camera. None of the run's detected cuts was a real camera cut.
- **Blends between two objects.** Moved ordinals also blend two objects without a snap. Some transforms moved more than 20 units in a tick, with a median of 123. The cherry item (`BGCHERRYITEM`, actor 79) moved up to 2,443 units in its list 4, at ordinals 0 to 40, and actor 171 up to 720 in its list 6. Ordinals 1 to 3 of the player, the field's draw and the cherry item moved together in 177 frames, for a reason not found.
- **The cost.** On lavapipe a 1200-tick run took 8.8 s presenting once a frame and 45.2 s presenting six times. On the port's notes' host, an RTX 3090, over 4100 ticks, presenting six times a frame instead of once:
  - the game's median rose from 0.39 to 0.40 ms to 0.52 to 0.53 ms;
  - a frame's presents took 0.522 ms against 0.112 ms, about 0.087 ms a present;
  - the GPU's time a frame rose from 0.18 to 0.33 ms, its six presents back to back and one wait for the GPU after them;
  - the draws rose from 571,399 to 3,428,394.

So a frame's time moves to its submit, in core, and the measured runs present at a display's rate and count the snaps. Most of the snaps, and the blends between two objects, are Animal Crossing's identity, which 9b fixes, measured by 9a's counts.

**9a: a frame's time at its submit, and measured runs at a display's rate,** specified in full in [Step 9a](#step-9a-a-frames-time-at-its-submit-and-measured-runs-at-a-displays-rate) below.

**9b: Animal Crossing's identity and marks,** specified in full in [Step 9b](#step-9b-animal-crossings-identity-and-marks) below.

**9f0: the port's known faults,** specified in full in [Step 9f0](#step-9f0-the-ports-known-faults) below. 9f's survey, before its replay was specified, found six faults in the Animal Crossing port that a new game shows in its first minutes, and that a replay of the town would run into. They are fixed in a step of their own, built after 11d and before 9c.

**9c: resolution and widescreen.** The display's aspect following the window live: a resize, a drag, fullscreen or a display of another pixel density lays out again from the next present, with no setting changed. The 3D views widened to it with their vertical field of view kept, the culling hook ([decisions.md](decisions.md) D40) so widescreen leaves simulation unchanged, render scale, and their settings, among them the `sonar.*` off switch that keeps the original 4:3, pillarboxed. 9c's survey found that nothing sets the aspect or the render scale from a window: a port sets them through `sl_render_desc`, or `sl_render_set_aspect` and `sl_render_set_scale`, and Animal Crossing's sets neither. Nothing resizes a window during a run, and a virtual window's image is fixed at its create. No kit marks a view's anchor, so the GPU sink's widening shows every game 4:3 between bars. Animal Crossing culls actors against its projection in the draw pass, but the update pass reads what the cull decided, and the bg items, insects, fish and balloons cull in the update pass, so a widened cull would change the simulation. Dynamic resolution needs the windows' GPU time, which no present measures yet, a render scale between whole numbers, and an upscaler, so it moves to 9e. The step is three, in this order, each specified in a document change of its own before it starts:

- **9c1: the window followed,** specified in full in [Step 9c1](#step-9c1-the-window-followed) below. The bound window's pixel size sets the main target's aspect and render scale from the next present. `sonar.video.widescreen` turns the aspect's following off, back to the logical size, and `sonar.video.render_scale` sets the scale, by default the smallest that covers the window. `sl_window_set_size` resizes a window, a virtual one too, and the port's `--resize` resizes its window at a tick. Proved by a replay resized between 4:3, 16:9 and 21:9, its replay line and state hashes the headless run's.
- **9c2: the 3D views widened,** specified in full in [Step 9c2](#step-9c2-the-3d-views-widened) below. Kits mark the anchors of their middleware's views: emu64's perspective views of the world stretched, so they see further to the sides, and its orthographic and screen-space views centered, by a rule core holds for any kit. The port marks HUD the game draws in 3D views, its wipes, through a marker of the kit. The frame's clear becomes a view of the whole display. The frame's hash covers the anchors, so the replay lines' hashes change once, and the 1x goldens' frames do not. Widescreen goldens are the port's own frames, their middle against Dolphin's 1x frame, and a goldens run takes an aspect through a virtual display and the player's settings (`sl_goldens_display`). Proved by goldens at 16:9 and 21:9, and with widescreen off in a 16:9 display, the 1x goldens' frames.
- **9c3: the culling hook.** A library call that gives draw code the display's widening, the same in every run, for a port's culling hook ([decisions.md](decisions.md) D40). Animal Crossing's actor cull keeps the game's result for `NO_CULL`, `drawn` and deletion, and draws by the widened one; the bg items gain a drawing flag beside `cull_flag`; the field's `G_CULLDL` widens in the kit. The culls in the update pass keep the game's result. HUD that tests the screen is 9d's. Proved by goldens with the edges drawn, and the town replay's state hashes and simulation lines unchanged with widescreen on and off.

**9d: menu and HUD scaling.** The 2D layer's anchors at any resolution and aspect, placed again from the present that shows a window's change; menus, text and HUD scaled apart from the 3D view, by a UI-scale setting; and an ultrawide safe area, 16:9 by default, that keeps the items anchored to an edge within reach, with a setting that widens it to the display. The behavior is the library's, generic for any game, and kits set the anchors of their middleware's 2D; a game's own layout code is not a reference for it. Proved by goldens at 16:9 and 21:9, at two UI scales, with the safe area on and off, and with widescreen off, every element at its 4:3 place.

**9e: upscaling, anti-aliasing and dynamic resolution.** Every upscaler and anti-aliasing mode sonarlib has, switched at runtime from the settings menus, supersampling among them: the scene drawn above the window's resolution and filtered down to it ([rendering.md](rendering.md), Post-processing and upscaling). Proved by a golden at each tier, supersampling's among them. Dynamic resolution moves here from 9c: a controller holds a GPU frame-time target by the render scale, between whole numbers, through an upscaler, on the windows' GPU time measured with fences ([rendering.md](rendering.md), Dynamic resolution). Proved also by a measured run that holds its target.

**9f: input replays.** Input replays and the town replay the M6 exit measures, and the frame-rate sweep's requirement 1 through state dumps ([decisions.md](decisions.md) D31) at each rate, uncapped and with interpolation off. It also gives the identity and marks 9b leaves to the town replay (Step 9b, Leaves out). 9f's survey found that no test has an input source. Headless, the port starts no input module, and `ac_port_window` runs offscreen with no device events, so no test gets past the title's Start. The step is four, in this order, each specified in a document change of its own before it starts: 9f1 to 9f3 after 9f0 and before 9c, and 9f4 after 9e, since 9c to 9e need 9f3b's state hashes and not 9f4's marks:

- **9f1: replay scripts and the town replay, headless,** specified in full in [Step 9f1](#step-9f1-replay-scripts-and-the-town-replay) below. A host tool builds a recording from a script, and the port replays it headless. The town replay is a script in the port's tests.
- **9f2: replays in a window.** Deterministic runs paced by the wall clock, so that a game played in a window records what a headless replay reproduces. 9f2's survey found it three steps of different risk, so it is three, in this order, each specified in a document change of its own before it starts:
  - **9f2a: deterministic windows,** specified in full in [Step 9f2a](#step-9f2a-deterministic-windows) below. Virtual time paced by the host clock, frames timed on the runtime's clock, and the port's `--replay` under `--window`. Proved by the town replay in a window, which gives the headless replay's lines.
  - **9f2b: recording live input,** specified in full in [Step 9f2b](#step-9f2b-recording-live-input) below. A device script, which feeds the input module device events at given retraces as a window's pump would, so that a test plays through the window's devices, bindings and profile. The port's `--record`, under `--window`. Recordings that carry their start: the program and build, the packages, the calendar, the settings and the port's data, such as its random seed. Settings changed during a run recorded with their tick, and the clock offset applied at a tick instead of at once, which 9f2's survey found reaches the game mid-tick (`time.cpp`, `cpu.cpp`). Host devices kept out of a test's recording. Proved by a recording made in `--window` offscreen from a device script, which replays headless and in `--window` to the recording run's line.
  - **9f2c: saves in replays,** specified in full in [Step 9f2c](#step-9f2c-saves-in-replays) below. Recordings that carry the saves, and replays on a memory store seeded from them, never the player's. A recording that ends when the window closes. The card's busy result as a dispatch point in deterministic mode. The port's save faults that 9f2's survey found: `famicom.arc`'s icons and the palettes copied past their ends.
- **9f3: state hashes and dumps, and interpolation off.** 9f3's survey found the setting independent of the hashes, and needed by their proof with interpolation off, so it is two steps, in this order, each specified in a document change of its own before it starts:
  - **9f3a: interpolation off,** specified in full in [Step 9f3a](#step-9f3a-interpolation-off) below. `sonar.video.interpolation`, on by default, which a player turns off for the console's frames as they were shown, or to cost a weaker host less: a window then presents each frame once, at alpha 1, and nothing between, as `sl_loop_desc`'s zero `present_rate` does. Its spec settles how a window's pacing, the loop and a port's own alpha follow the setting, how the overlay draws while it is open, and the overlay's switch. Proved by a window with the setting off, which presents each frame once, bit-identical to the frame, and by the title replay in a window with the setting off, which gives its headless line.
  - **9f3b: state hashes and dumps,** specified in full in [Step 9f3b](#step-9f3b-state-hashes-and-dumps) below. `sl_state_add` and a hash of the registered state at each tick boundary, the port's registrations, `--state-hashes`, `--dump`, `--dump-tick` and a symbol manifest, and `--measure` with `--replay`. Proved by the town replay's hashes, the same headless and in a window, uncapped and with interpolation off, through the setting, and over its first 3000 ticks measured at 144 Hz and 360 Hz; and by a planted change found at its tick and named. Its build found that a pointer into a game thread's stack compares by value in a dump, so two clean runs' dumps differ: dumps now record game threads' stacks, and two port bugs it found, the empty ports' pads and JUTConsole's list, are fixed with it. It then found the host's padding left undefined in the dolphin_os kit's queues and mutexes, which their init now clears, and adapter statics that share the game's names, which manifest patterns now tell apart by file. A record run's file, like a window replay's, runs past its headless replay's, so `ac_port_record` checks a prefix, not equal files. Its survey found that nothing resizes a window during a run, and that a virtual window's image is fixed at its create. So the resizes during a replay that this step was to prove move to 9c, which builds the live re-fit a resize needs and already proves a resize during a replay; 9c's proof now also checks the state hashes unchanged. The whole town replay at both rates is 9f4's sweep.
- **9f4: 9b's leftovers.** The identity and marks 9b leaves to the town replay, with the replay extended to the river, the beach, a door and a tree; the replay's date is decided in its spec. So are Dolphin's movies, which 9f1 left to 9f3's dumps, with the Dolphin traces of the town replay that the M6 exit asks for. Proved by the sweep at 144 Hz and 360 Hz on the town replay, with zero unexplained snaps and nothing stray, and goldens taken with `--replay`.

- **Decided (2026-11-07):**
  - A frame's time is the latest tick's at its submit, in core, for every port: a frame belongs to the tick in progress when it reaches the presenter. Moving the port's `ac_frame_begin` after the retrace wait would fix Animal Crossing alone.
  - Until input replays (9f), a port's measured run at a display's rate is how the frame-rate sweep runs on a port. Requirement 1 is checked by the `measured` line, the same at each rate, until 9f3's state dumps. Requirement 2 stays core's, which `sweep_scene` checks at every rate. Requirement 3 is presents never going backward by frame and alpha, and 4 is the snaps by cause.
  - **Unexplained snaps.** A snap is explained when something the game did gives it:
    - a mark: `SL_SNAP_EXPLICIT`, `SL_SNAP_FORGET`, `SL_SNAP_CUT` or `SL_SNAP_ALL`;
    - nothing to blend from: `SL_SNAP_UNMATCHED`, a new object or one without an id;
    - a history gap: `SL_SNAP_GAP`.

    It is unexplained when only the library's checks found it: `SL_SNAP_ROTATION`, `SL_SNAP_DISTANCE`, `SL_SNAP_DUPLICATE` or `SL_SNAP_AUTO_CUT`. Each says a mark is missing or that identity paired two objects. A port marks a real turn past 90° in one tick with `SL_XF_SNAP`. The sweep's requirement 4 is unchanged, since every snap still has its cause recorded. Zero unexplained is the M6 exit's stronger measure.
  - 9a measures only. Zero unexplained snaps is 9b's.
  - **Parts.** What one actor draws many of, each in a slot of the game's own (particles, effects, blocks, items), is a part: an owner inside the actor's owner, keyed by its slot, so that each keeps its ids as others come and go. The marker and its ids are the kit's, generic. Where parts open, and by which slot, is the port's.
  - **Owner snaps.** An owner that jumps snaps by `sl_owner_snap`, in core, for every id of the owner at once: transforms, frame meshes and instances. The kit queues them for its next task, as it queues forgets.
  - **The snap distance places.** It applies only to transforms that place a draw in a perspective view. A light's, a texture matrix's or an unused transform's jump teleports nothing drawn, so those snap by their turn alone. The distance is the world's, and an orthographic view's units are its own, a screen's, a layout's or a font's, so there a transform snaps by its turn, its marks and its identity alone (found building 9b).
  - **Texture matrices are their owner's.** The kit numbers them in their owner's count, so its forgets and snaps cover them, and an instance's and a frame mesh's never share an id.
  - **Static actors.** Actors the game keeps in static tables take owners by table and slot, which hold from build to build, as an address outside main memory does not.

#### Step 9a: a frame's time at its submit, and measured runs at a display's rate

- **Does:** two changes in core, and their use in the port.
  - A frame's simulation time is stamped at its submit, not at its begin. A frame begun in one tick and submitted in the next is the next tick's, and blends.
  - `sonar/measure.h` presents each frame at a display's rate: at each of the display's times in the frame's tick, at the clock's alpha for that time. It counts the presents, the presents held, the display times late, the frames dropped, any present going backward, and the snaps by cause, once a pair.
  - Animal Crossing's port gains `--present-hz`, and a presents line after the measure line.
- **Why:**
  - The row's proof asks for the frame-rate sweep at 144 Hz and 360 Hz and for zero unexplained snaps. A measured run presents each frame once, at alpha 1, where nothing blends (7b), and nothing counts a port's snaps.
  - The prototype (above) found every frame of the port held at alpha 1, because its time was stamped at its begin. Any game that begins its frame before its retrace wait holds every frame the same way, so the fix is in core.
  - 9b is measured by the counts this step gives.
- **Found by a prototype** (the stamp at submit, and four presents a frame at fixed alphas in the measure module; never committed): the findings above, in [Steps 9a to 9f](#steps-9a-to-9f-presentation).
- **Settled here:**
  - **The stamp.** `Renderer::submit` sets `sim_ns` from the latest tick's simulation time, where `frame_begin` set it. frame.hpp's comment reads "the latest tick's simulation time at submit", and render.hpp's `tick` and `render_tick_boundary` say the frames submitted from then on are stamped with it. So:
    - **The hold.** The presenter holds the latest frame at alpha 1 once a tick has begun since that frame's submit.
    - **The gap.** Two frames' times are their submits'. A frame begun before a load and submitted after it gaps from the frame before the load.
    - **Unchanged.** A frame submitted before any runtime ticked still has no time, and never gaps or holds. The frame hash does not hold the time.
  - **`sonar/measure.h`,** its header comment and these declarations changed, the rest as 7b and 7e left them:
    ```c
    /* Measured runs (validation.md, Performance budgets, Measured runs): a run timed frame by frame on the GPU sink, its
       presents the same run after run, so that what the render module counts at them (sl_render_stats) is too.

       Frames. The game thread calls sl_measure_frame after each sl_frame_submit it measures, and waits there while the
       main thread, in sl_measure_serve, presents the frame (sl_render_present: the main target, with no window). No
       later frame can be submitted meanwhile. After each present the main thread waits for the GPU to finish it
       (sl_render_wait_gpu), so each present begins with the GPU idle.

       Presents. With no present rate, each frame is presented once, at alpha 1. With one, the display's times are
       base + sl_rate_time_ns(present_rate, j) for j from 0, base being the runtime's time (sl_runtime_time_ns) at the
       first hand-over. A frame handed over at time h, the next tick due at d (sl_tick_next_deadline_ns), is presented
       at each display time t from h with t < d, in order, at alpha sl_clock_alpha(t); a time once presented is never
       presented again. A display time before h with no present is late. A frame left no display time is dropped: it is
       not presented, and the next frame blends from it. While no tick is due (d is UINT64_MAX), the frame is presented
       once at alpha 1. The presents are made at once, one after another: the module never waits for a display time,
       so the game's time must stand still while the frame waits, as it does under os (os.h) or when the waiting thread
       is the one that begins ticks (runtime.h).

       Times, on the host's monotonic clock, in nanoseconds:
       - game: from one sl_measure_frame's return to the next call: what the game did for the next frame, its recording
         and submit included. Under os the game threads run one at a time, under its one CPU token. Every frame handed
         over has one, a dropped frame's included.
       - prepare: sl_render_stats' prepare_ns from the end of the previous frame's last present to the end of this
         frame's: the render worker's preparation of the frame, and of any dropped since.
       - present: sl_render_present's own work, its time less the present_wait_ns and gpu_wait_ns it adds, over the
         frame's presents.
       - gpu: sl_render_wait_gpu's gpu_ns after each of the frame's presents, summed: the GPU's work for them, and what
         was left of the copies the render worker submitted for the frame.
       A dropped frame has no prepare, present or gpu time. The first frame has no game or prepare time: its game time
       has no start, and its prepare holds the frames submitted before it. Each time's median is of the first
       max_frames frames timed, its count, total and maximum of every one. */

    #include <sonar/base/rate.h>
    #include <sonar/render.h>
    #include <sonar/sonar.h>

    typedef struct sl_measure_desc {
        uint32_t max_frames;  /* the frames each time's median covers, allocated at open; above 0 */
        sl_rate present_rate; /* the display's rate (rate.h); {0, 0}: each frame presented once at alpha 1 */
    } sl_measure_desc;

    typedef struct sl_measure_stats {
        uint64_t frames; /* frames presented */
        sl_measure_time game;
        sl_measure_time prepare;
        sl_measure_time present;
        sl_measure_time gpu;
        uint64_t presents; /* sl_render_present calls */
        uint64_t held;     /* presents shown at alpha 1 (sl_resolved_frame.alpha) when asked for less */
        uint64_t late;     /* display times passed with no present */
        uint64_t dropped;  /* frames handed over with no display time left, so not presented */
        uint64_t backward; /* presents of an earlier frame than the present before, or of the same one at a lower alpha */
        uint64_t pairs;    /* frames presented with a previous frame to blend from (previous_serial not 0) */
        /* Transforms by cause (sl_resolved_frame.snap_counts) at each pair's first present: every present of a pair
           snaps the same transforms. */
        uint64_t snaps[SL_SNAP_CAUSE_COUNT];
        /* Snaps only the library's checks found: ROTATION, DISTANCE, DUPLICATE and AUTO_CUT (time-and-interpolation.md,
           Snapping). */
        uint64_t unexplained;
    } sl_measure_stats;

    /* Starts measuring, keeping up to max_frames of each time for the medians, allocated now: nothing allocates after.
       SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while open, SL_ERROR_UNSUPPORTED on
       the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL desc, a max_frames of 0 or a present rate neither {0, 0} nor
       valid, SL_ERROR_OUT_OF_MEMORY. Main thread, after sl_render_init. */
    SL_API sl_result sl_measure_open(const sl_measure_desc* desc);

    /* Presents each frame sl_measure_frame hands over, as the present rate says, each present followed by a wait for
       the GPU, until sl_measure_stop: SL_OK then; a frame whose presents have begun has the rest first, timed, their
       waits included. A failed present's or wait's error, after which it measures nothing. SL_ERROR_NOT_INITIALIZED
       while not open. Main thread. */
    SL_API sl_result sl_measure_serve(void);
    ```
    `sl_measure_frame`, `sl_measure_stop`, `sl_measure_get_stats` and `sl_measure_close` keep their declarations and comments.
  - **The module as built** (`src/core/measure.cpp`):
    - **The hand-over.** `sl_measure_frame` reads h and d on the game thread, after the game time's end and before the lock, and posts them with the frame.
    - **The display times.** The main thread keeps the next display index, from 0. For each frame it skips the indices before h, counting them late, then presents at each index before d, from the first at or after h.
    - **Each present.** It calls `sl_render_present` with the time's alpha and a resolved frame of its own, then `sl_render_wait_gpu`. From the resolved frame it counts the hold, the pair and, at a pair's first present, the snaps, and it compares the serial and the alpha with the present before for `backward`.
    - **A stop.** A frame whose presents have begun gets the rest before `sl_measure_serve` returns, as a present begun was finished before.
    - **At no present rate,** each frame is presented once at alpha 1, as today.
    - **Allocation.** The resolved frame's arrays belong to the renderer, so nothing allocates after open.
  - **Known approximation.** When one tick hands over two frames, the first takes every display time left in the tick, and the second is dropped, though a display would show the second for the rest of the tick. The port's runs had none: at 144 and 360 Hz they dropped no frame.
  - **`ac_port --present-hz <n>`:**
    - It takes a whole number from 1 to 1000 and gives `present_rate` `{n, 1}`. Without it the rate is `{0, 0}`, as today.
    - It needs `--measure`, and with `--reference` it is refused. Either refusal exits 2 with the usage.
    - The main thread opens the module with the tick limit as `max_frames`, as today, and the rate.
  - **The presents line.** At the limit, after the measure line and before the `measured` line, on the game thread, with `--reference` too:
    ```
    ac_port: presents <hz> count <n> held <n> late <n> dropped <n> backward <n> pairs <n> unexplained <n> none <n>
        unmatched <n> explicit <n> forget <n> cut <n> all <n> duplicate <n> rotation <n> distance <n> gap <n> auto-cut <n>
    ```
    on one line. `<hz>` is the flag's value, or 0 without it. The causes are `snaps`, in `sl_snap_cause`'s order.
  - **The baseline** in the port's notes: `--measure` with `--ticks 4100` at no rate, at 144 Hz and at 360 Hz, three runs of each on the default device, given as 7b's baseline gives its figures, with the presents line's counts. Zero unexplained snaps is not asked for here.
- **Files:**
  - sonarlib: `include/sonar/measure.h` and `include/sonar/render.h` (comments); `src/core/measure.cpp`; `src/core/render/renderer.cpp`, `frame.hpp` and `render.hpp`; `tests/unit/core/render_test.cpp`; `tests/gpu/measure_test.cpp`; the docs below.
  - The port: `port/adapter/main.c`, `port/tests/measure_test.cmake`, `port/README.md` and `port/NOTES.md`.
- **Behavior kept:**
  - In sonarlib, every frame hash, pixel, readback, golden and count. `sweep_scene`, `sweep_tick30` and the hold's test ("a tick that submits no frame holds the latest one at alpha 1") pass as they are: their frames are begun and submitted in one tick.
  - A measured run at no present rate presents as today, each frame once at alpha 1.
  - In the port, the play line, `ac_port_play`, `ac_port_diff`, `ac_port_window`, which presents at alpha 1, the goldens, which capture at alpha 1, and `ac_seam_audit`'s counts. The measure and `measured` lines of a run without `--present-hz` are unchanged.
- **Leaves out:**
  - Animal Crossing's identity and marks, and zero unexplained snaps: 9b.
  - `--window` presenting at the clock's alpha, which would show the blends between two objects until 9b.
  - The sweep's other rates, uncapped and with interpolation off, and state dumps at each rate: 9f3, with input replays.
  - Each transform's monotonicity across presents in the port. The presents line counts a present going backward by frame and alpha. `sweep_scene` checks each transform.
  - The overlay showing the snaps.
  - The reference at a display's rate.
  - Medians a present, and spreading a frame's presents over real time.
- **Proof:**
  - **`core_render`,** two new cases:
    - "a frame begun in one tick and submitted in the next is that tick's, and blends". A tick at 0 and a frame at x = 0. A tick at 33 ms, a frame begun. A tick at 66 ms, then that frame records x = 1 and is submitted. A present at 0.5 shows alpha 0.5 and x = 0.5, unsnapped. Then a tick at 99 ms without a frame, and a present at 0.5 holds it: alpha 1, x = 1.
    - "a frame begun before a load and submitted after it gaps from the frame before". A tick at 1 s and a frame. A frame begun, then ticks at 1.1, 1.2 and 1.3 s, then it is submitted. A present at 0.5 snaps every transform with `SL_SNAP_GAP`.

    Before the change, the first case holds at alpha 1, and the second neither gaps nor blends.
  - **`gpu_measure`,** new cases. A game thread starts a deterministic runtime, tick rate and video rate `{60, 1}`, submits frames, waits with `sl_tick_wait`, and stops the runtime after `sl_measure_stop`. The present rate is `{144, 1}`: 2.4 display times a tick, display time j in tick k while 2.4k <= j < 2.4(k + 1), and j = 12 at exactly the start of tick 5 (83,333,333 ns). Each frame draws, three times, a strip 8 pixels wide and the target's height by one transform with an id, at x = 4k pixels in tick k:
    - (a) "gpu measure: frames presented at the display's times in their ticks, at the clock's alpha". 10 frames, one a tick, ticks 0 to 9, giving 3, 2, 3, 2, 2, 3, 2, 3, 2 and 2 presents. Checks:
      - `frames` 10, `presents` 24;
      - `held`, `late`, `dropped` and `backward` 0;
      - `pairs` 9, `snaps[SL_SNAP_NONE]` 9, `unexplained` 0;
      - `game.count` 9, `present.count` and `gpu.count` 10;
      - `sl_render_stats` with `frames_presented` 24 and `draws` 72.

      The last present, j = 23, is at alpha 7/12: the strip's left edge at 34.33. Read back, pixel 33 of its row is black, 34 and 41 lit, and 42 black. That holds only for alphas from 0.375 to 0.625, so neither a hold (alpha 1) nor alpha 0 passes.
    - (b) "gpu measure: display times passed are late, a frame from a tick before is held, and a frame left no time is dropped". Ticks 0 to 3 submit a frame each, and tick 4 none. Tick 5 submits one, then waits for tick 6 before handing it over. Tick 6 submits nothing more. Tick 7 submits two, and tick 8 one. Checks:
      - `presents` 17;
      - `late` 5, the times of ticks 4 and 5;
      - `held` 2, both of tick 5's frame's presents in tick 6;
      - `dropped` 1, tick 7's second frame;
      - `frames` 7, `pairs` 6, `backward` 0, `game.count` 7.
    - (c) "gpu measure: snaps are counted once a pair, unexplained apart from marked". Five frames, one a tick. Frame 3 turns the transform half a turn from frame 2, and frame 5 moves it by `SL_XF_SNAP`. Checks:
      - `snaps[SL_SNAP_ROTATION]` 1 and `snaps[SL_SNAP_EXPLICIT]` 1, though their frames are presented two or three times;
      - `unexplained` 1;
      - at `{0, 0}`, the same counts.
    - (d) The refusals case gains these: a NULL desc, and present rates `{144, 0}` and `{0, 1}`, give `SL_ERROR_INVALID_ARGUMENT`.
    - The existing cases open with a desc at `{0, 0}`, with their checks unchanged, and check `presents` equal to `frames` and `held`, `late`, `dropped` and `backward` 0.
  - **`ac_port_measure`:**
    - The measured runs at no rate print the presents line between the other two. Its hz is 0, its count the measure line's frames, and its `held`, `late`, `dropped` and `backward` are 0. The two runs' presents lines are the same.
    - `--present-hz 144` without `--measure`, and with `--measure --reference`, exit 2.
    - New runs: `--measure --ticks 1200 --present-hz 144` and `--present-hz 360`, the kit's, once each, about 65 s more on lavapipe. Each:
      - exits 0 with its three lines;
      - has the `measured` line of the kit's runs at no rate;
      - has their ticks, and its frames plus its dropped equal their frames;
      - has a count above its frames, and 360's above 144's;
      - has `held` and `backward` 0.

      The two runs' `dropped`, `pairs`, `unexplained` and eleven causes are the same.
  - **The baseline:** the port's notes give the numbers above (Settled here), from runs of the step as built.
  - **Gates:** dev `check-tests`; `gpu`; ci-clang with 0 warnings; clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, and none skipped.
- **Docs:**
  - time-and-interpolation.md:
    - Model: a frame's time is its submit's, so a frame begun in one tick and submitted in the next blends; the hold is from a tick begun since the latest frame's submit.
    - Snapping: which causes are explained and which unexplained.
    - Any rate, for any game: the measured runs count the unexplained snaps until the overlay shows them.
  - validation.md:
    - Frame-rate sweep: until input replays, a port runs it as measured runs at each rate, and how each requirement is checked there.
    - Performance budgets, Measured runs: the present rate, the display's times, late, held and dropped, the snaps once a pair, and the times over a frame's presents.
  - porting-model.md, "A port's measured run": a display's rate, the presents line, and the reference at no rate.
  - architecture.md, Threads: a measured run's game thread waits until its frame is presented, once or at each of the display's times in its tick.
  - render.h: `sl_render_present`'s hold and `sl_resolved_frame.alpha`, from a tick begun since the latest frame's submit.
  - roadmap.md: the 9a paragraph points here; "Steps 2a to 7h and 9a are specified"; row 9a done.
  - The port's README, `--present-hz` and the presents line; its notes, Measured runs: the runs after 9a.

#### Step 9b: Animal Crossing's identity and marks

- **Does:** gives every moving thing Animal Crossing draws an identity of its own and marks the game's jumps, so that 9a's measured runs show no unexplained snap. It changes core, the emu64 kit and the port:
  - **Core.** `sl_owner_snap` snaps all of one owner's ids in a frame. The snap distance applies only to transforms that place a draw in a perspective view.
  - **The kit.**
    - Parts, owners inside an owner, opened by a marker of their own.
    - Texture matrices take ids in their owner's count, so forgets and snaps cover them.
    - `sl_emu64_snap` and `sl_emu64_snap_all` queue marks for the next task.
    - A `strays` count.
  - **The port.**
    - A part for each particle, effect, field block and bg item drawn, and for each of the logo's layers.
    - Owners for the actors kept in the game's static tables.
    - Marks for wraps, first moves and scene changes.
    - A snap distance.
    - `--window` presents at the clock's alpha.
- **Why:**
  - **The row's proof.** It asks for zero unexplained snaps at 144 Hz and 360 Hz. 9a's baseline counts 13,678 unexplained.
  - **Blends between two objects.** They snap nothing and show wrong motion. 9a found them in the cherry item, the field's draw and the lights.
  - **The window.** `--window` presents at alpha 1 until those blends are gone (9a, Leaves out).
  - **What the fix needs.** Each cause is an identity the kit gives by draw order where the game draws many things from one actor, or a jump the game makes without a mark. Each fix is a generic mechanism in core or the kit, used at the game's sites by the port.
- **Found by a prototype** (owners by address for the weather's and effects' slots, static owners, texture-matrix ids apart, and dumps of every resolved transform; never committed). Its runs were `--measure --ticks 4100 --present-hz 360`, 3539 pairs a run:

  | Run | Unexplained | Of note |
  |---|---|---|
  | Before | 13,678: rotation 3,672, auto-cut 10,006 | 210,943 transforms without an id; 9,417 drawn unowned |
  | The weather's particles by slot | 34, rotation | auto-cut 0; forget 224, with 195 forgets refused past the default 256 `max_snaps` |
  | The effects by slot alone | 13,698 | |
  | Both | 1 | forget 352 |
  | Both, the static owners, and texture-matrix ids apart | 1: a font joint of the title logo (`ANIMAL_LOGO`), in its orthographic view 5 | unmatched 3,987, unowned 0, refused 0 |

  - **The weather.** Each of its 100 particle slots is drawn by its profile's draw. As slots fill and empty, each ordinal moved to another particle: the rotation snaps, and in view 4, the weather's, the detected cuts.
  - **Texture-matrix collisions.** A frame mesh's texture matrices and an instance's, at the same ordinal of one owner, took the same ids: 7,510 duplicate snaps, 1,135 invalid draws and 3,755 problems, until their ids were apart.
  - **Static actors.** The actors outside main memory are the NPCs and structures, kept in the game's static tables. They had no owner, and their transforms no id.

  In the last run, transforms that blended but moved more than 20 units a tick were blends between two objects:

  | Where | Transforms | Median move | Largest | Cause |
  |---|---|---|---|---|
  | The weather's lights | 12,882 | 109.7 | 246.8 | ordinals 1 to 3, at the game's light list changing |
  | Every other owner's lights | 531 each | 109.7 | 246.8 | the same 177 frames: 9a's "ordinals 1 to 3 together" |
  | The cherry item's (`BGCHERRYITEM`) opaque joints | 1,912 | 204 | 678.8 | one owner's ordinals for every item it draws; 749 kept their id with another mesh |
  | The title logo's font joints | 720 | 86.7 | 2,573.5 | its layers' ordinals, in view 5 |
  | The field's draw (`FIELD_DRAW`), bg opaque | 54 | 640 | 651 | its blocks' ordinals |
  | Weather ordinal 0 | 242 | 199.6 | 200.7 | a particle wrapped by ±200 |
  | The shrine's texture matrices | 5 | 31.8 | 64 | texture scrolls wrapping |
  | The train (`TRAIN0`) | 1 | 2,242 | | its first move after it was made |
  | The field's draw, translucent | 1 joint, 1 texture matrix | 1,431, 31 | | a block, and a scroll wrapping |

  Real motion in the world's views is smaller:
  - the player at most 4.99 units a tick, the NPCs 2.96, the effects 3.44 and the weather's particles 15.5;
  - the camera at most 13.26 units and the player 28.73° a tick;
  - the smallest wrong blend 56.6.

  So a snap distance of 40, the game's unit (`mFI_UNIT_BASE_SIZE`), parts real motion from the blends between two objects. The lights and the texture scrolls moved further but place no geometry. The logo's font joints are in its orthographic font view, whose units are not the world's, and where the distance does not apply (Settled, The snap distance places). The 8 transforms without an id were `sys_dynamic`'s joints in view 7, unmatched and so explained. No view placed by matching differed between frames, and the run had no camera cut or turn past 90° in a tick.

  The parts for the bg items, the field's blocks and the logo, the first moves, the scene changes and the distance rule come from these dumps and were not tried; the build's runs prove them. The prototype keyed owners by address, which differs from build to build. The step keys parts by the game's own slots and the static actors by their table and slot, which do not, and keeps every owner below 2^32 for the markers' w1.
- **Settled here:**
  - **`sl_owner_snap`,** in `sonar/render.h` after `sl_xform_snap`:
    ```c
    /* Every transform, frame mesh and instance of SL_ID(owner, n) in this frame shows this frame unblended, as
       sl_xform_snap shows one: an owner that jumped. Applies wherever they are set in the frame, before or after this
       call. Any owner, 0 included. SL_ERROR_BUSY past max_snaps calls of it and sl_xform_snap together in a frame;
       SL_ERROR_INVALID_ARGUMENT for a frame not being recorded. Game thread. */
    SL_API sl_result sl_owner_snap(sl_frame* frame, uint64_t owner);
    ```
    - **What the frame keeps.** It keeps `owner_prefix(sl_id_make(owner, 0))` for each call, sorted at submit as the snaps are.
    - **Overflow.** A call when `snap_count + owner_snap_count` is `max_snaps` counts an overflow and returns `SL_ERROR_BUSY`.
    - **Prepare.** Its EXPLICIT check marks a transform or frame mesh whose id's prefix is one of them, as it marks an id in the snaps.
    - **Resolve.** The instance match skips an instance whose id's prefix is one of them, as it skips a forgotten one.
    - **The hash.** After the normals, only when the count is above 0, it appends the count and then the sorted prefixes, so frames without owner snaps hash as before.
    - **Comments.**
      - `SL_SNAP_EXPLICIT`: "sl_xform_snap, sl_owner_snap or SL_XF_SNAP".
      - `max_snaps`: "per frame: sl_xform_snap and sl_owner_snap calls, and sl_xform_forget calls between submits; 0: 256".
      - `sl_frame_instance` and `sl_frame_mesh` name `sl_owner_snap` beside `sl_xform_snap`.
  - **The snap distance places.**
    - **Which transforms.** It applies only to a transform that places a draw in a perspective view: one of such a draw's `desc.xforms`, or the root of one.
    - **Perspective views alone.** `snap_distance` is in the world's units, which a port picks from its world's scale. An orthographic view's units are its own, a screen's, a layout's or a font's, so a distance in the world's means nothing there.
      - **Orthographic.** A view is orthographic when its projection's last row is (0, 0, 0, w): its clip w does not depend on position.
      - **What snaps there.** A transform that places draws only in orthographic views snaps by its turn past 90° in a tick, by marks and by identity. So cut detection in an orthographic view counts only those jumps.
      - **Both.** A transform that also places a draw in a perspective view snaps by distance.
    - **What the build found.** `ANIMAL_LOGO`'s title letters, in its font view (view 5, set by `mFont_SetMatrix`), move up to 311 units a tick on an easing curve (`aAL_title_draw`, `ac_animal_logo.c`). One letter's x went from 4,132 to -740, by 81, 134, 179, 218, 250, 275, 294, 306 and 311 units a tick, then by less, down to 46. That is real motion, which should blend.
      - **With the distance there.** The build's first runs had 1,408 unexplained snaps at every rate, all the logo's: 160 distance snaps of the title's joints, which set off auto-cut in 32 frames of view 5, 1,248 more (576 joints, 576 texture matrices and 96 lights).
      - **Elsewhere.** There was no turn past 90° and no distance snap outside view 5.
    - **How.** Prepare works out a byte per transform from the draws in perspective views, and match's distance test reads it.
    - **The rest.** Lights' transforms, texture matrices and transforms no draw uses snap by their turn alone: none of them places geometry, so a jump in one shows no teleport.
    - **`snap_distance`'s comment:** "a matched transform that places a draw in a perspective view (one of its transforms, or such a joint's root) and moves further than this, times the larger of 1 and its largest scale, snaps; orthographic views snap only by turn, marks and identity; 0: never by distance".
    - **The default.** It stays 0.
  - **runtime.h:** `sl_clock_alpha`'s comment reads "1 when stopped and before the first tick", as `TickClock::alpha` does.
  - **Parts,** in `kits/emu64/include/sonar/emu64/gfx.h`:
    ```c
    /* A part marker: a G_NOOP of this tag whose w1 is from 0 to 2^24 - 1 opens part w1 of the innermost owner, as the
       owner sl_emu64_part(owner, w1); an owner marker with w1 0 closes it. Parts nest, a part opened inside a part
       being the enclosing part's: sl_emu64_part(sl_emu64_part(owner, outer), inner). A part marker outside every
       owner, or with w1 from 2^24, opens nothing: what it holds keeps the enclosing owner's ids and counts, and its
       close closes nothing; each counts in strays. emu64's dl_G_NOOP only logs an unknown tag. */
    #define SL_EMU64_TAG_PART 0x54u
    ```
    - **`sl_emu64_part`,** in `emu64.h`: `static inline uint64_t sl_emu64_part(uint64_t owner, uint32_t part) { return sl_id_make(owner, part); }`, the part's owner. A port forgets or snaps a part by it.
    - **Compile and replay.** Compile ends the model at a part marker, as at an owner marker, and adds `Op::part`. Replay calls a new `Visitor::part(const Replay&, uint32_t part)`.
    - **The recorder.**
      - **An open.** It opens part w1 of the innermost scope, an owner or a part, as a scope, with its own counts and joints.
      - **A marker that opens nothing.** That is a part marker outside every owner or out of range, or an owner or part open whose scope does not fit. The innermost scope counts it in a skip count, and the matching close takes one off it. This replaces `lost_`. Out of range and outside every owner count in strays; a scope that does not fit counts in refused.
      - **Lights.** A part marker starts no new stretch of lights. Lights recorded inside a part take ids in the innermost owner's count, not a part's, so a part's draws use its owner's lights, recorded once, and parts add no light.
      - **Forgets.** Forgetting an owner does not forget its parts.
  - **Texture-matrix ids in the owner's count:**
    - **Ordinals.** An owner's or part's joints and lights take ordinals 0 to 2^23 - 1, and its instances and frame meshes 0 to 2^24 - 1 each.
    - **An instance's.** Its texture matrices take a base of 2^23 plus a running count the scope keeps, which reserves 2 a section. Section i's matrix n is base + 2i + n, below 2^23 + 2^22.
    - **A frame mesh's.** Its matrix n is 2^23 + 2^22 + 2k + n, k being the frame mesh's ordinal in its scope.
    - **Out of range.** An ordinal past its range takes no id: what needs it is refused, counted in refused, which the port's measured runs require to be 0.
      - **Never id 0.** Inside an owner the recorder never sets an id of 0, for which core would take the next of the owner's own ordinals (`sl_owner_begin`), one the kit gives another transform.
      - **No wrap.** A scope's counts stop at their range's end, so they cannot wrap back into it.
      - **Outside every owner** nothing has an id, as today.
    - **The result.** `sl_emu64_forget`, `sl_emu64_snap` and `sl_emu64_snap_all` cover texture matrices. An instance's and a frame mesh's can no longer share an id.
  - **Marks,** in `emu64.h`:
    ```c
    /* The owner jumped: sl_owner_snap(owner) in the next task's frame. A refusal, or a queue that cannot grow, counts
       in refused. */
    SL_API void sl_emu64_snap(sl_emu64* emu, uint64_t owner);
    /* Nothing blends in the next task's frame: sl_frame_snap_all. */
    SL_API void sl_emu64_snap_all(sl_emu64* emu);
    ```
    A task does the forgets queued, then the owner snaps, then the snap-all, then records.
  - **`sl_emu64_stats.strays`,** a new `uint64_t` after `view_overflows`: closes with nothing open, part markers outside every owner or out of range, and owners and parts left open at a task's end, which the recorder closes.
  - **The port's glue** (`port/adapter/include/port/emu64_glue.h`):
    - **Parts.**
      - `ac_emu64_part_open(graph, u32 part, marks)` and `ac_emu64_part_close(graph, marks)` write part markers into the eleven lists and take back the unused ones, as the owner calls do.
      - `Gfx* ac_emu64_part_open_at(Gfx** gfx_pp, u32 part)` and `ac_emu64_part_close_at(Gfx** gfx_pp, Gfx* mark)` do the same in one list a draw holds open.
    - **Marks.**
      - `ac_emu64_forget_part(actor, part)`, `ac_emu64_snap_part(actor, part)` and `ac_emu64_snap_actor(actor)` each act on the actor's eleven owners, or on the part of each.
      - `ac_emu64_snap_all()` snaps the whole frame.
    - **With no kit** (`--reference`), none of them writes or marks anything.
    - **Static actors.**
      - **The call.** `ac_emu64_actor_table(u32 table, const void* base, u32 stride, u32 count)` registers a table of actors outside main memory. An actor inside element k is slot k, its key 2^27 + table × 2^8 + k. `owner_open`, `owner_close` and `forget_actor` use the key.
      - **Its tables.** Table 0 is the NPCs' (`aNPC_n_actor_cl_tbl`, registered in `aNPC_keep_actor_class`, which aligns each buffer within its element). Table 1 is the structures' (`aSTR_actor_cl`, registered in the structure clip's setup loop).
      - **Rules.** Registering a table again replaces it. Main memory stays at most 2^27 bytes, asserted where `dolphin_os.c` sets its size, so offsets and keys stay apart and `key << 4 | list` stays below 2^32.
    - **First moves.**
      - **The record.** `ac_emu64_actor_made(actor)`, after each `ct_proc` call in `Actor_ct` and `Actor_info_call_actor`, records up to 256 actors by their keys, not their pointers, so an actor freed before the snap snaps only owners no draw uses.
      - **The snap.** The next `Actor_info_call_actor`, before its loop, snaps each recorded actor's owners and clears the record.
      - **Past 256.** It snaps the whole frame.
    - **Scene changes.** `game_ct` (`src/game.c`) calls `ac_emu64_snap_all()`: every scene change goes through it.
    - **The report.** Its line prints `strays <n>` after `unowned <n>`.
  - **The game's sites,** each under `#ifdef SONAR_PORT`:
    - **The weather** (`ac_weather.c`, and `ac_weather_sakura.c`, `ac_weather_leaf.c` and `ac_weather_snow.c` for the wraps).
      - **Parts.** `DrawWeatherPrv` opens a part for slot i (0 to 99) around its profile's draw.
      - **Forgets.** `GetWeatherPrv` forgets the part of the slot it claims.
      - **Snaps.** `aWeatherSakura_CheckSakuraScroll`, `aWeatherLeaf_CheckLeafScroll` and `aWeatherSnow_CheckSnowScroll` snap the part of a particle they wrap.
      - **The actor.** It is `Common_Get(clip).weather_clip->actor`, and a particle's part is its index in `priv`.
    - **The effects** (`ef_effect_control.c`).
      - **Parts.** `eEC_actor_draw` opens a part for index i around each effect's `draw_proc`.
      - **Forgets.** `eEC_MakeEffect` forgets the part of the index it claims.
      - **The actor.** It is the effect control actor that holds `eEC_CLIP`.
    - **The bg items** (`bg_item_common.c_inc`, `bg_xmas_item_draw.c_inc`).
      - **The loops' parts.** Both type-1 loops, and `bXI_draw_loop_type1_xtree`, open a part around each position they draw. Its key is `(block × 256 + ut) × 16 + j`:
        - block is `bz × 7 + bx`, from the draw table;
        - ut is the position's unit, `draw_pos - &draw_data.draw_pos[1]`, from 0 to 255;
        - j is the draw list's index in `bg_item_common_draw_item_body`, 0 for the shadow.

        The largest key is 286,719. A position with ut or j out of range (j from 16) opens no part. `bg_item_common_draw_item` and `bg_item_common_draw_item_body` hand block, the draw table and j to the loops in file statics. The shadows' parts go into the sub-list `gfxopen` makes, which the shadow list calls.
      - **The pools' parts.** Each element of a pool drawn takes part 2^23 + kind × 256 + slot. The kinds are drop 0, fruit drop 1, pit 2, ten coin 3, fade 4 and hole 5, around each element's draw.
      - **Forgets.** `fade_entry`, `ten_coin_entryR`, `drop_entry_main`, `hole_effect_entry` and `pit_entry` forget the part of the slot they fill, through the clip's `bg_item_actorx`.
    - **The field's draw** (`ac_field_draw.c`): `aFD_DrawBlock` opens part `bz << 8 | bx` of the block around its body.
    - **The title logo** (`ac_animal_logo.c`): `aAL_actor_draw` opens parts 1 for the back, 2 for the title, 3 for the copyright and trademark, and 4 for "press start".
  - **The port's settings,** in `main.c`'s render desc: `max_snaps` 8192 and `snap_distance` 40. A frame's first moves can snap 256 actors' 11 owners, 2,816 calls, beside the weather's forgets and wraps, 11 calls a part. The prototype refused 195 forgets at the default 256.
  - **`--window`** presents at the clock's alpha: `t = sl_window_frame_begin(shown); alpha = t != 0 ? (float)sl_clock_alpha(t) : 1.0f;`, given to `sl_render_present` and `sl_window_present`.
- **Files:**
  - sonarlib:
    - `include/sonar/render.h` and `include/sonar/runtime.h`;
    - `src/core/render/render_api.cpp`, `renderer.cpp`, `render.hpp`, `frame.hpp`, `resolve.cpp`, `null_sink.hpp` and `null_sink.cpp`;
    - `kits/emu64/include/sonar/emu64/gfx.h` and `emu64.h`, `kits/emu64/src/compile.hpp`, `compile.cpp`, `replay.hpp`, `replay.cpp`, `record.hpp`, `record.cpp` and `emu64.cpp`;
    - `tests/unit/core/render_test.cpp`, `tests/synthetic/sweep_scene_test.cpp` and the kit's tests;
    - the docs below.
  - The port:
    - `port/adapter/emu64_glue.c`, `include/port/emu64_glue.h`, `main.c` and `dolphin_os.c`;
    - the game's files:
      - `src/actor/ac_weather.c`, `ac_weather_sakura.c`, `ac_weather_leaf.c`, `ac_weather_snow.c`, `ac_field_draw.c`, `ac_animal_logo.c`, `ac_structure_clip.c_inc` and `npc/ac_npc_ctrl.c_inc`;
      - `src/effect/ef_effect_control.c`;
      - `src/bg_item/bg_item_common.c_inc` and `bg_xmas_item_draw.c_inc`;
      - `src/game/m_actor.c` and `src/game.c`;
    - `port/tests/play_test.cmake`, `measure_test.cmake` and `diff_test.cmake`;
    - `port/README.md` and `port/NOTES.md`.
- **Behavior kept:**
  - **In sonarlib,** every frame hash, pixel, readback, golden and count of a frame without owner snaps. A transform a draw in a perspective view uses snaps by distance as before. `sweep_scene` and the existing cases that snap by distance pass with their causes as they are, their cameras made perspective: their projections were orthographic, the identity of `render_test`'s `view_desc` and the scale of `sweep_scene`'s `camera_at`.
  - **In the port:**
    - The ticks, retraces, GX bytes, DVD reads, audio and sound hash of every line, and the `measured` line's game.
    - The goldens, pixel for pixel.
    - `ac_port_window`'s checks.
    - `ac_seam_audit`'s counts.
  - **What may change.** The frame hash, the instances, compiles and draws change with the markers, and `unowned` falls to 0.
- **Leaves out,** to 9f4, on the town replay, unless said:
  - View ids: no view placed by matching differed in the run.
  - Camera cuts and turns past 90° in a tick: the run had none.
  - The other pools: the insects (`ac_insect`), the signs (`ac_sign`), `ac_effectbg`, the fish shadows (`ac_gyoei`), the statues (`ac_douzou`), the police station's lost and found (`bg_police_item`, its items by type in the order of their units), and any other actor that draws many things by draw order, which the replay's runs find.
  - Texture-scroll wraps, which need each scroll's period; texture matrices snap by turn alone.
  - Lights kept apart where the game's light list changes. Lights snap by turn alone.
  - `sys_dynamic`'s 8 transforms without an id.
  - A per-view distance, for a game whose world is drawn orthographic, when a port needs one.

  Any unexplained snap the build's runs find past these stops the build, which reports its source.
- **Proof:**
  - **`core_render`,** new cases:
    - "sl_owner_snap snaps the owner's transforms, frame meshes and instances, set before or after it". Two frames whose owner's transforms, a frame mesh and an instance all match and blend. In the second, `sl_owner_snap` is called after one transform is set and before the rest. Present at 0.5: each is `SL_SNAP_EXPLICIT` and the instance's draws do not match. Another owner's transform still blends.
    - "sl_owner_snap and sl_xform_snap share max_snaps". With `max_snaps` 2, one call of each, then either gives `SL_ERROR_BUSY` and an overflow.
    - "the hash is unchanged without owner snaps, and covers them with". A frame's hash with no owner snap is the same as before the step; one owner snap changes it, and the order of two does not.
    - "the snap distance applies only to transforms that place a draw". `snap_distance` 10, and transforms moving 50 between frames:
      - a light's;
      - a texture matrix;
      - one no draw uses.

      Each blends. The same transform as one of a draw's snaps `SL_SNAP_DISTANCE`, and so does the root of a joint a draw uses.
    - "the snap distance applies only in perspective views". `snap_distance` 10, and transforms moving 50 between frames. One placing a draw in an orthographic view blends. One placing a draw in a perspective view snaps `SL_SNAP_DISTANCE`, and so does one placing a draw in each.
    - "an orthographic view cuts by turns alone". Eight transforms placing an orthographic view's draws, `snap_distance` 10:
      - all moving 50 in a tick: no cut, and each blends;
      - all turning past 90° in a tick: the view cuts, `SL_SNAP_AUTO_CUT`.
  - **The kit's tests:**
    - the part marker compiles to `Op::part` and ends the model;
    - part ids are `SL_ID(sl_emu64_part(owner, part), n)`;
    - lights recorded in a part take its owner's ids, and a part marker does not record them again;
    - a stray part, an out-of-range part, a stray close and a part left open each count one in `strays`, and what they hold keeps the enclosing ids;
    - an instance's and a frame mesh's texture matrices at the same ordinal take different ids, in their owner's prefix;
    - texture matrices snap `SL_SNAP_FORGET` after `sl_emu64_forget`, `SL_SNAP_EXPLICIT` after `sl_emu64_snap` and `SL_SNAP_ALL` after `sl_emu64_snap_all`;
    - the queue's order, and a refusal counted in refused;
    - an ordinal past its range takes no id, refused, and a scope's count stops at its range's end.
  - **`ac_port_measure`.**
    - Its report pattern gains `strays`, and `check_report` asks for `unowned` 0 and `strays` 0.
    - The kit's runs at no rate, 144 Hz and 360 Hz each have `unexplained` 0.
    - The reference's snaps are not checked.
  - **The other tests.** `ac_port_play`'s and `ac_port_diff`'s patterns gain `strays`.
  - **The baseline.** The port's notes give, from runs of the step as built, 4100 ticks at no rate, 144 Hz and 360 Hz, three runs of each on the default device, with zero unexplained snaps.
  - **Gates:**
    - dev `check-tests`, `gpu`, ci-clang with 0 warnings, and clang-format;
    - the port's `ctest` against the new library, with the disc, Dolphin and lavapipe, none skipped;
    - the goldens unchanged.
- **Docs:**
  - **time-and-interpolation.md:**
    - Identity, emu64's paragraph: parts, the static actors' keys, and texture matrices in their owner's count.
    - Snapping: the distance row for transforms placing a draw in a perspective view, and `sl_owner_snap` among the marks.
    - Identity reuse: forgetting a part.
    - Any rate: zero unexplained in Animal Crossing's measured runs.
  - **rendering.md:**
    - the `DISTANCE` cause, as Snapping's row;
    - the hash's owner snaps;
    - emu64's paragraph: parts, a part inside a part owned by the enclosing part, and texture matrices in their owner's count.
  - **The headers:** render.h, runtime.h, and the kit's gfx.h and emu64.h; `null_sink.hpp`'s note on the hash.
  - **roadmap.md:**
    - row 9b done;
    - the 9b paragraph points here;
    - "Steps 2a to 7h, 9a and 9b are specified";
    - row 9f and its paragraph gain what this step leaves out.
  - **The port's README:** `--window` blends at the clock's alpha, and `strays` in the line.
  - **The port's notes:**
    - parts and the static actors' keys in the glue;
    - every new edit in the edits list;
    - the play lines as they now read;
    - Measured runs after 9b.

#### Steps 11a to 11d: playing and saving

Steps 11a to 11d are not on the rendering path. They make `ac_port --window` something a player can play and save in:

- 11a: settings that persist, the overlay, fullscreen, volume and rumble strength, specified in full in [Step 11a](#step-11a-the-players-platform) below;
- 11b: sonarlib's half of saves that stay in the console's formats, which is views of card files and the converters they are written with, specified in full in [Step 11b](#step-11b-card-files-in-the-consoles-bytes) below;
- 11c: Animal Crossing's saves on its two cards, specified in full in [Step 11c](#step-11c-animal-crossings-saves) below;
- 11d: moving saves between the port and Dolphin, specified in full in [Step 11d](#step-11d-moving-saves-between-the-port-and-dolphin) below.

They are built after 9b and before 9c, so the steps after them are tried in a game that keeps its towns.

#### Step 11a: the player's platform

- **Does:** gives a windowed port what a player expects of a PC game, in sonarlib, for any port, and uses it in Animal Crossing's `--window`:
  - **The overlay's input.** `sl_window_pump` hands the overlay its events itself: keys, text, the pointer, the wheel, mouse buttons, gamepads and focus. What the overlay takes never reaches input. Today no port can route them, since the pump gives every event straight to input.
  - **Video settings.** `sl_window_settings_bind` binds a window to `sonar.video.mode`, `sonar.video.pacing` and `sonar.video.frame_limit`. F11 and Alt+Return switch it between windowed and fullscreen, and the pointer hides over it while it is fullscreen.
  - **Volume.** `sl_audio_set_output_gain` and `sonar.audio.volume`, applied by the audio device after the mix statistics, so the mix's hash stays the game's.
  - **Rumble strength.** `sonar.input.rumble`, over input's per-port strength.
  - **The port.** `--window` keeps its settings in the player's config directory, binds them with os's system settings, shows the overlay on F1 with a page of its own, and takes `--user-dir` and `--set`.
- **Why:**
  - The user plays Animal Crossing in `--window`. Today every run starts at the same window, mode and volume, and nothing the player sets survives the run.
  - The overlay exists (`sonar/ui.h`), but nothing reaches it: ui.h asks the port to route events, and the port never sees them.
  - Step 11c's saves need the player's user directories, which `--window` does not mount today (`SL_FS_INIT_NO_USER_MOUNT`).
  - The system settings (`sl_os_settings_bind`) are what the console kept in its SRAM: the sound mode the game's options set should last, as on the console.
- **Found by a prototype** (SDL 3.4.18, the `dummy` and `offscreen` video drivers, the `dummy` audio driver):
  - Borderless fullscreen switches on and off on both video drivers, with `SDL_EVENT_WINDOW_ENTER_FULLSCREEN` and `SDL_EVENT_WINDOW_LEAVE_FULLSCREEN`. Exclusive fullscreen is refused on both: they list no display modes, so `SDL_GetClosestFullscreenDisplayMode` fails, and `sl_window_set_mode` returns `SL_ERROR_UNSUPPORTED`. Tests switch to borderless, and test the refusal with exclusive.
  - `SDL_SetAudioStreamGain` and `SDL_GetAudioStreamGain` read back 0.5, 0 and 2 on the dummy audio driver's stream.
  - Pushed `SDL_EVENT_TEXT_INPUT` (UTF-8 `"hé"`), `SDL_EVENT_MOUSE_MOTION` (12.5, 7), `SDL_EVENT_MOUSE_WHEEL` (0, 1) and `SDL_EVENT_WINDOW_FOCUS_LOST` come back from `SDL_PollEvent` unchanged, so the window tests can push every event the overlay takes. `SDL_StartTextInput` and `SDL_StopTextInput` turn `SDL_TextInputActive` on and off on the dummy driver.
  - SDL3's text event points at memory SDL frees at a later poll, so the platform layer copies the text.
  - A pushed `SDL_EVENT_KEY_DOWN` never reaches SDL's keyboard state (`SDL_GetKeyboardState`), which `platform::device_snapshot` reads. So what a device holds when the overlay opens or closes comes from the events the window system saw, not from a snapshot, and tests can push keys.
  - `SDL_HideCursor` and `SDL_ShowCursor` read back through `SDL_CursorVisible` on both video drivers, and `SDL_SetWindowFullscreen` sets `SDL_WINDOW_FULLSCREEN` at once there.
- **Settled here:**
  - **The overlay's events.**
    - **Who routes.** The window system, inside `sl_window_pump`. The runtime links no ui code: `sl_ui_init` installs a route, two functions, in the window system, and `sl_ui_shutdown` clears it. The route outlives a stopped window system and a restarted one, as the overlay may start first. A port with its own platform layer still calls `sl_ui_handle_event`; ui.h's Input paragraph now says the window system routes for ports on it.
    - **Order, for each input event (keyboard, mouse button, gamepad):**
      1. The fullscreen keys (below), when a window is bound. A press they take goes nowhere else.
      2. The overlay, as an `sl_ui_event`. A press or a gamepad axis it takes goes no further.
      3. Input, as today.

      A release always reaches input, whatever the overlay did with it, as ui.h's rule asks. Releasing a key input never saw pressed is harmless: it reads as released.
    - **Events for the overlay alone.** New platform event kinds, which go only to the route and are dropped when no route is installed:
      - `pointer`: a window and a position in its screen coordinates, from `SDL_EVENT_MOUSE_MOTION`;
      - `wheel`: steps, positive right and up as SDL gives them; the overlay's x is positive left, so the pump negates x;
      - `text`: UTF-8 from `SDL_EVENT_TEXT_INPUT`, copied into the event, at most 63 bytes, cut at the last whole character;
      - `window_focus`: a window, and whether it gained or lost focus.
    - **Translation.** Keys are HID usages in both. Mouse buttons: SDL's 1 (left), 2 (middle), 3 (right), 4 and 5 become the overlay's 0, 2, 1, 3 and 4. Gamepad buttons are the same numbers. Gamepad axes: the value over 32767, clamped to -1 to 1; triggers 0 to 1. Pointer positions are in the window's screen coordinates, the units `sl_ui_frame`'s width and height take with `sl_window_info`'s `width`, `height` and `pixel_density`.
    - **What each device holds.** The window system keeps, for each keyboard and gamepad, two states: what the device holds as its events said (keys and buttons down, each axis's last value, starting from the snapshot it joined input with), and what input was told. They differ only while the overlay takes the device's input. Fixed-size bit sets and six axes a device: nothing allocates.
    - **When the overlay starts or stops taking a device's input.** At the start of each pump and after each event the overlay takes, the pump reads the route's `wants` bits (`sl_ui_wants_input`), and at a change, at the pump's time:
      - It starts wanting the keyboard: text input starts on every window, and input gets a release for each key it was told a keyboard holds, so a key held as the overlay opened stops acting in the game.
      - It starts wanting gamepads: input gets, for every gamepad, a release for each button it was told is held, and each axis it was told is away from rest at rest (0).
      - It stops wanting either: text input stops (keyboard), and input gets each difference between what the device holds and what input was told, so a key or stick still held as the overlay closes acts again at once.
      - Windows created while the overlay wants the keyboard start with text input on.
    - **Mice** are left as today: the overlay takes mouse events over its own windows, and a mouse button's release always reaches input.
  - **Video settings,** `sl_window_settings_bind(sl_window window)`:
    - **The first call** registers, with `SL_SETTING_APPLY_FRAME`:
      - `sonar.video.mode`: choice `windowed`, `borderless`, `exclusive`;
      - `sonar.video.pacing`: choice `vsync`, `mailbox`, `immediate`, `limiter`;
      - `sonar.video.frame_limit`: int 0 to 1000, the limiter's rate in Hz, 0 meaning the display's refresh rate.

      Their defaults are the window's mode and pacing when first bound, and its limiter's rate rounded to whole Hz. Values the settings file or the command line hold are adopted at registration, as for any setting.
    - **Every call** binds the window, replacing any other, and applies the three settings' values in effect to it at once: `sl_window_set_mode` on its display, when the mode differs from the one the platform reports; `sl_window_set_pacing` with `{frame_limit, 1}`, or `{0, 0}` for 0. Later changes apply at the next presented frame, through a watch.
    - **Refusals.** A mode the platform refuses is logged by the platform layer, and the window keeps its mode. The setting keeps the player's choice, so the next run tries it again.
    - **Results:** `SL_ERROR_NOT_INITIALIZED` without the window system, `SL_ERROR_INVALID_ARGUMENT` for a stale window, a registration's error as it comes. A window destroyed while bound is unbound.
    - **The fullscreen keys.** While a window is bound, a press of F11 (HID 68), or of Return (HID 40) or keypad Enter (HID 88) while either Alt (226, 230) is held, sets `sonar.video.mode`:
      - to `windowed` when the bound window is fullscreen as the platform reports it now (`sl_window_info.mode`, which follows a window manager's own switch);
      - otherwise to the last fullscreen mode the platform took this session, `borderless` until it has taken one, so a refused `exclusive` is not asked for again.

      It applies at the next presented frame, like any change, and is stored, so the next run opens the same way. When the setting already holds the mode a press sets, no watch sees a change, so the window system applies the mode to the bound window at once instead: a press then acts after a window manager's own switch, or after the platform refused the mode the setting holds (found in review: the press did nothing in both). The last fullscreen mode is forgotten when the window system shuts down. The press goes nowhere else: not to the overlay, not to input, so Alt+Return never presses Start. The window system follows the Alt keys from the key events it sees and forgets them when a window loses focus.
    - **The pointer** hides while the bound window is fullscreen and the route wants nothing (the overlay is hidden, or no route is installed), and shows otherwise, decided at the end of each pump (`platform::show_pointer`, called only at a change).
  - **Volume.**
    - `sl_audio_set_output_gain(float gain)`, 0 to 1, and `sl_audio_output_gain()`: the device sink's gain, `SDL_SetAudioStreamGain` on its stream (`platform::audio_set_gain`). It is applied after the mix statistics and the capture callback, so `sl_audio_get_mix_stats` and the hash are the game's at any volume. It is kept across `sl_audio_init` and `sl_audio_shutdown`, 1 until set, and set on each device as it opens. The null sink ignores it. Any thread.
    - `sl_audio_settings_bind()` registers `sonar.audio.volume`, int 0 to 100, default 100, `SL_SETTING_APPLY_NOW`. The gain is (volume / 100)²: half the slider is about a quarter of the amplitude, -12 dB, which sounds about half as loud. Binding again re-applies it.
  - **Rumble strength.** `sl_input_settings_bind()` registers `sonar.input.rumble`, int 0 to 100, default 100, `SL_SETTING_APPLY_NOW`, and sets every port's strength to it over 100 now and at each change (`sl_input_port_set_rumble_strength`). It needs input running. A restarted input starts every port at full strength, so binding again re-applies it. Input reads a port's strength atomically, so the setting may change on any thread, as every setting may (found in review: the strength was a plain float written by the setter's thread and read by `sl_input_update`).
  - **Binding.** All three binds need `sl_init`, and register on their first call; settings are never unregistered before `sl_shutdown`. A bind after one that failed keeps the settings that one registered, registers the rest and installs its watch, which is never installed twice. Each is for the main thread.
  - **The pipeline list during the run** (found when built: `ac_port --window` ends with `_Exit` while the game's threads still run, as a port whose game never returns must, so the render module never shut down and the GPU sink never wrote its list; a crash or a killed process loses it the same way). The sink writes the list while it runs too, for any port:
    - **When.** In `submitted`, on the thread that submits, once the list is stale, no pipeline was claimed in the last 120 frames submitted (since the last frame that claimed one, or since init), and no write of the list is running: in the frame that reaches 120, or a later one while a write still runs. A scene's first frames make its pipelines, so the list is written about once a scene, after them. The count is of frames, not time, so a deterministic run writes at the same frame each time.
    - **How.** That thread copies the keys of the pipelines made, as the shutdown write does, into a buffer the sink keeps for it (`pipeline_slots` records, made at init), counts the list as no longer stale, and hands the write to a writer of its own: a job system of one worker the sink starts at init, which nothing else uses or waits on. So the file, which `fs::host_write_atomic` syncs, is never written on the thread that submits. The sink's pipeline workers would not do: a thread waiting on them runs any job queued, and they run jobs inline when none started. Without the writer, the list is written at shutdown only, as before.
    - **A failed write** logs the shutdown write's warning, once a run for every failed write, the shutdown's included. The next pipeline made makes the list stale again.
    - **At shutdown** the sink stops the writer, which finishes a running write, then its pipeline workers, then writes the list if it is still stale, as before.
    - **`sl_render_stats.pipeline_lists_written`**, new, at the end of the structure: the lists the sink wrote this run, counted as each write succeeds. The frames, their hashes and the other statistics are as before.
  - **The port, under `--window`:**
    - **User directories.** `sl_fs_init` mounts `user:` and `config:` with org `sonarlib` and app `animal-crossing`: on Linux `~/.local/share/sonarlib/animal-crossing` and `~/.config/sonarlib/animal-crossing`. `--user-dir <dir>` puts them all under one directory instead (`sl_fs_desc.user_root`), for portable installs and tests. Headless runs keep `SL_FS_INIT_NO_USER_MOUNT`, so they never read or write the player's files.
    - **The pipeline list.** fs starts before the render module, so the GPU sink keeps its list as `pipelines.slpc` in `SL_USER_DIR_CACHE`: on Linux `~/.cache/sonarlib/animal-crossing`, or `<dir>/cache` with `--user-dir`.
    - **The settings file.** After `sl_fs_init`, `sl_settings_load_file(NULL)` reads `config:settings.toml`. No file is a first run. A file that does not parse prints `ac_port: <host path>:<line>:<column>: <message>; it is left as it is` to stderr. The run goes on at the defaults and never saves the file, so the player's text is never overwritten. The port prints `ac_port: settings <host path>` at start, so the player can find it.
    - **`--set <key>=<value>`,** any number of times, after the file: `sl_settings_override`, for the session, never saved. A malformed one is a usage error at once. After the last bind, each must name a registered setting that holds its override (`sl_settings_is_overridden`): one naming a key nothing registers, or with a value its setting refused, is a usage error naming the assignment (found in review: both were dropped without a word).
    - **Binds, in order:**
      1. `sl_os_settings_bind`, after the overrides and before `sl_os_start`, so the game boots with the stored system settings;
      2. once the window is created, `sl_window_settings_bind`, `sl_audio_settings_bind` and `sl_input_settings_bind`.
    - **The overlay.** `sl_ui_init(NULL)` after the binds, F1 its toggle, and an `Animal Crossing` page: a Controls section with the keys and gamepads as step 6k gives them, a line each for F1 and for F11 or Alt+Enter, and a Files section with the settings file's and the user directory's host paths.
    - **Each present.** After `sl_render_present` and before `sl_window_present`, `sl_ui_frame` with:
      - the window's `width`, `height` and `pixel_density`, from the `sl_window_get_info` the loop already reads;
      - the time since the last frame;
      - the window;
      - the frame `sl_render_present` resolved, when it returned `SL_OK`.

      The loop's own `sl_input_update` goes: `sl_window_pump` calls it.
    - **Saving.** A watch marks the settings changed, from whichever thread applied the change. The main loop saves the file (`sl_settings_save_file(NULL)`) when they changed and the overlay is not shown, and at the end of the run before the window line, each time only when they changed since the last save, and never when the file did not parse. So a run that changes nothing leaves the file as it was, the player's comments with it (a save writes the stored values as tables). `--set` is never a change: the overrides are made before the watch. A failed save prints `ac_port: cannot save settings: <result>` and the run goes on.
    - **The window line** gains `pacing <vsync|mailbox|immediate|limiter> limit <Hz> gain <gain> pipelines <n> warmed <n> lists <n>`: the pacing and limiter rate from `sl_window_info` at the end, the limiter's rate in whole Hz, 0 for none, `sl_audio_output_gain` with three decimals, and `sl_render_stats`' `pipelines`, `pipelines_warmed` and `pipeline_lists_written`.
- **Files:**
  - sonarlib:
    - `src/platform/include/platform/platform.hpp`, `src/platform/sdl3/sdl3_platform.cpp`, `src/platform/null_platform.cpp`: the `pointer`, `wheel`, `text` and `window_focus` events; `text_input(window, on)`; `show_pointer(on)`; `audio_set_gain(gain)`;
    - `include/sonar/window.h`, `src/core/runtime/window.hpp`, `window.cpp`, `window_api.cpp`: the route, the bind, the fullscreen keys and the pointer;
    - `include/sonar/ui.h` (Input), `src/core/ui/ui_api.cpp`: installing and clearing the route;
    - `include/sonar/audio.h`, `src/core/audio/audio_api.cpp`: the output gain and its bind;
    - `include/sonar/render.h`, `src/core/render/gpu_sink.cpp`, `tests/gpu/render_test.cpp`: the pipeline list during the run;
    - `include/sonar/input.h`, `src/core/input/input_api.cpp`: the rumble bind;
    - `tests/unit/core/window_test.cpp`, `tests/unit/core/audio_device_test.cpp`, `tests/unit/core/input_test.cpp` (or the file input's settings cases sit in);
    - `tests/CMakeLists.txt`: `core_window` links `sonar_core_internal`, and `core_audio_device` links `sonar_platform` too, to read the device's gain back; `src/platform/CMakeLists.txt`'s comment names that test among what links the platform;
    - the docs below.
  - The port (a branch from step 9b's):
    - `port/adapter/main.c`;
    - `port/tests/window_test.cmake`, `port/CMakeLists.txt` (the test's arguments);
    - `port/README.md`, `port/NOTES.md`.
- **Internal interfaces** (C++, not public):
  - `struct sonar::EventRoute { int (*handle)(const sl_ui_event&); uint32_t (*wants)(); }` and `void sonar::set_event_route(const EventRoute*)` (`window.hpp`), null to clear. Main thread.
  - `platform::Event` gains `float x, y` (pointer, wheel), `char text[64]` (text) and `bool focused` (window_focus). It stays a fixed size, so nothing allocates per event.
  - `void platform::text_input(uint32_t window, bool on)`, `void platform::show_pointer(bool on)`, `void platform::audio_set_gain(float gain)`; the null platform's do nothing.
  - `float platform::audio_gain()`, for tests: the device's gain as the platform reads it back (`SDL_GetAudioStreamGain`), 0 with no device open, and always 0 on the null platform.
- **Behavior kept:**
  - Without a route, and with the overlay hidden, every keyboard, mouse and gamepad event reaches input as before, except the fullscreen keys' presses while a window is bound.
  - No setting is registered until a port binds, so a port that binds nothing sees no change.
  - The mix's statistics and hash, at any volume.
  - Headless runs of the port: `ac_port_play`'s, `ac_port_diff`'s, `ac_port_measure`'s and the goldens' lines are 9b's. They mount no user directory, read no settings file and register no setting.
- **Leaves out:**
  - Rebinding the controls in the overlay, and moving a device to another port there.
  - Choosing the fullscreen display, as display ids do not last across runs: fullscreen is on the display the window is on.
  - Muting when the window loses focus, and pausing.
  - The settings of 9c to 9e: resolution, scale, upscalers.
  - Reset (`sl_os_reset`) from the overlay.
  - The Saves page's store: 11c.
- **Proof:**
  - **`core_window`,** new cases, on the dummy driver. The test links `sonar_core_internal`, as `core_ui` does, so a fake route (`set_event_route`) can record what it gets and take what the case says. Input's side is read through `sl_input_gc_read` on port 0 and its device queries.
    - "the route gets every event, translated". A route that takes nothing records, in order: a key (HID 26, W, down and up); text `"hé"`; the pointer at (12.5, 7); the wheel at SDL's (1, 1) as (-1, 1); SDL's mouse buttons 1, 2 and 3 as 0, 2 and 1; a virtual gamepad's A and its left stick at 16384 as about 0.5. The key, the buttons and the stick also reach input, as before.
    - "what the route takes goes no further, except releases". A route that takes everything: W's press, a mouse button's press and the stick's motion do not reach input; W's release and the button's release do.
    - "input lets go while the route wants a device, and catches up after". W pressed with no route wanting the keyboard: input holds W. The route's wants turn to the keyboard: at that pump input releases W, and text input is on (`SDL_TextInputActive`). D pressed and W released meanwhile, both taken. The wants turn off: at that pump input holds D and not W, and text input is off. The same with the gamepad bit: the stick held right reads at rest in input while wanted, and right again after.
    - "the overlay itself". With `sl_ui_init`: F1's press shows the overlay, and neither it nor a following W press reaches input; F1 again hides it; W's next press reaches input. After `sl_ui_shutdown`, F1's press reaches input.
    - "without a route, every event reaches input". The existing key and gamepad cases, unchanged.
    - "F11 and Alt+Return switch a bound window". Bound: F11's press sets `sonar.video.mode` to `borderless`, `sl_window_info.mode` reads borderless after the next `sl_window_frame_begin`, and the press does not reach input; nor does it reach a route that takes everything. F11 again: windowed. Alt held and Return pressed: borderless, and input sees Alt but not Return; Return's release reaches input. An unbound window: F11 reaches input, and the mode is unchanged.
    - "F11 acts when the setting already holds its mode". The platform leaves fullscreen on its own (`platform::set_window_mode` behind the window system's back) while the setting holds `borderless`: F11 enters borderless again. The platform enters fullscreen on its own while the setting holds `windowed`: F11 leaves it. `exclusive` refused by the platform (the dummy driver's refusal, or a fake one) from windowed: F11 enters `borderless`, and the setting holds `borderless`. After the window system shuts down and starts again, F11 from windowed enters `borderless` though the last run took `exclusive`.
    - "the video settings apply at the next presented frame". `sonar.video.pacing` set to `limiter` and `frame_limit` to 90: `sl_window_info` still reads VSync until `sl_window_frame_begin`, then limiter at 90/1. `sonar.video.mode` set to `exclusive` on the dummy driver: refused, logged, and the window stays as it was; the setting reads `exclusive`.
    - "the bind adopts stored values". `sl_settings_load_text` with `sonar.video.pacing = "immediate"`, then the bind: the window reads immediate at once.
    - "the pointer hides over a fullscreen bound window", read back through `SDL_CursorVisible` after each pump: fullscreen with a route that wants nothing, hidden; the route wanting the mouse or the keyboard, shown; windowed, shown.
  - **`core_audio_device`,** new cases, on the dummy audio driver:
    - "the output gain reaches the device and not the mix". `sl_audio_set_output_gain(0.25f)` before init: the stream's gain reads 0.25 after init (through a test-only `platform::audio_gain`). A render at gain 0.25 and at 1 gives the same mix statistics.
    - "the volume setting's curve". `sonar.audio.volume` 50: gain 0.25; 0: 0; 100: 1. Out of range: refused, as any int setting.
  - **Input's tests,** a new case: `sl_input_settings_bind` with `sonar.input.rumble` 40 sets every port's strength to 0.4; a change to 0 stops a running rumble at the next update; bound before `sl_input_init`, `SL_ERROR_NOT_INITIALIZED`.
  - **`gpu_render`,** a new pipeline list case: a sink with a list path submits a frame that makes a pipeline, then frames that make none. `pipeline_lists_written` stays 0 through the 119th such frame and reaches 1 after the 120th, waited for while the sink runs (polling `sl_render_get_stats`, 10 s at most); the file then names the pipelines made, and a sink started from it warms them. A frame that makes another pipeline makes the list stale again, and shutdown writes it while it is, a second write; when the run's write left it current, the file's last write time is the same across the shutdown.
  - **`ac_port_window`** (port), now two runs under `OUT_DIR/user`, offscreen on lavapipe with the dummy audio driver as before:
    - **Settings round trip.** `config/settings.toml` written first with `sonar.video.pacing = "limiter"`, `sonar.video.frame_limit = 120`, `sonar.audio.volume = 50`, and `port.later.kept = 1`, a key no code registers. The run, `--window --ticks 1800 --user-dir OUT_DIR/user --set sonar.video.frame_limit=90`, keeps step 6k's checks, and its window line reads `pacing limiter limit 90 gain 0.250`. Afterwards the file holds `frame_limit = 120` (an override is never saved), `volume = 50`, and `port.later.kept = 1` unchanged.
    - **Unchanged settings.** The round trip's file starts with a comment line, and the run changes no setting: the file is byte for byte as written, the comment with it.
    - **The pipeline list.** After the first run, `user/cache/pipelines.slpc` exists and its window line has `lists` at least 1; the second run's has `warmed` above 0.
    - **Bad assignments.** `--set sonar.audio.volum=30` and `--set sonar.audio.volume=500`, each with `--window --ticks 60`, exit 2 naming the assignment; `--set` and `--user-dir` without `--window` exit 2.
    - **A broken file.** `config/settings.toml` replaced by a line that does not parse, and a run of `--ticks 120`: stderr names the file with line 1, the window line reads `gain 1.000`, and the file is byte for byte as written. Its exit status is not checked: 120 ticks reach no play.
    - The builder reports every line.
  - **Gates:**
    - dev `check-tests`, ci-clang with 0 warnings (`-Werror -Wsign-conversion`), clang-format;
    - `gpu`, for `gpu_ui` and `gpu_window` unchanged and `gpu_render`'s new case; asan-gpu, as the GPU sink changes;
    - the port's `ctest` against the new library, with the disc, Dolphin and lavapipe, none skipped; the goldens unchanged.
- **Docs:**
  - **platform.md:**
    - Windows and displays: Events (the pump routes to the overlay first, and the overlay's own events), and a Fullscreen keys bullet.
    - Input, Rumble: the strength setting.
    - Settings: the overlay's input paragraph, as the window system now routes; a list of the `sonar.video`, `sonar.audio` and `sonar.input` keys bound so far, and where each is bound.
  - **audio.md:** the output gain, after the mix.
  - **rendering.md:** Pipeline list, the writes during the run.
  - **The headers:** window.h (Events, the bind), ui.h (Input), audio.h, input.h, render.h (the statistic).
  - **roadmap.md:** row 11a done; "Steps 2a to 7h, 9a, 9b and 11a are specified".
  - **The port's README:** `--user-dir`, `--set`, where the files are, F1, F11 and Alt+Enter, the settings that matter to a player, and what a broken settings file does.
  - **The port's notes:** the program's setup order under `--window`, and the window line as it now reads.

#### Step 11b: card files in the console's bytes

- **Does:** lets a port keep the game's card code unchanged while its files stay in the console's bytes, for any game on `kits/card`:
  - **Views of card files.** A port gives `kits/card` a view for the files it names: two functions that convert a whole file between the console's bytes and the host's. The game then reads and writes those files in the host's layout, a part at a time as its card code does. The store, the save manager and export keep the console's bytes.
  - **sl-schema, for save structures.** The converters a view is written with:
    - member paths, `a.b.c`, so a structure's unnamed members and one member of a union are reached without a C type of their own;
    - unions whose member another member decides;
    - signed bitfield members;
    - bitfield members that are C bit-fields, in C;
    - `update_console`, which writes a structure's fields into console bytes already there and keeps every byte no field names;
    - `same`, which asserts that the port's type has the console's layout.
- **Why:**
  - Step 11c keeps Animal Crossing's 7,280 lines of card code. That code reads parts of its files straight off the card buffer, at 57 checksum and check sites and three partial reads of a few fields each. platform.md's way, converting at each copy between a structure and the card buffer with a checksum over the console's bytes, would edit every one of those sites. A view converts at the one place every byte passes, the card.
  - Animal Crossing's save files hold 67 bit-fields, two of them signed, 9 union types, and 12 structures and unions declared inside another, 4 of them unnamed members (gdb on the port's build). sl-schema today converts none of those; porting-model.md leaves them to the port's code.
  - A view is generic: any game whose card code reads its own structures off the card buffer uses it the same way, and the kit knows nothing of the game.
- **Found by a prototype** (GCC 16.2.1 and Clang 23.1.3, C11 and C++17, `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror`):
  - Assigning a masked unsigned value to an unsigned C bit-field without a cast builds clean on both compilers, in C and in C++.
  - A signed bit-field takes a sign-extended value: `(int64_t)((v & mask) ^ top) - (int64_t)top`, with `top` its top bit, in 64-bit arithmetic. In 32-bit arithmetic the subtraction overflows at a width of 32. A width of 64 is the whole container, `(int64_t)` of it.
    - Both compilers warn that the conversion may change the value, in C and in C++, with or without a cast to the member's declared type.
    - Inside `#pragma GCC diagnostic ignored "-Wconversion"` and `"-Wsign-conversion"`, which Clang reads too, it builds clean.
    - Built with `-fsanitize=undefined`, it round trips, on both compilers, in C and in C++:
      - every 7th of 2^29 patterns of an `s8 :5`, an `s8 :3`, an `s16 :12`, a `u16 :4`, a 3-bit enum, a `u8 :1` and an `s8 :1` together;
      - widths 32, 63 and 64 at 0, 1, the most positive and the most negative values and all ones.
  - Clang takes an unsigned bit pattern into a signed bit-field without a warning, and GCC warns, so sign-extending is the portable way.
  - C++ needs the cast for an enum member (C converts an integer to an enum implicitly), and `static_cast` to a bit-field's `decltype`, its declared type, builds clean.
  - `offsetof` takes a member path, `outer.un.x.b`, through an unnamed structure inside a union, in C and in C++, on both compilers.
  - `__typeof__` of a bit-field fails in C on both compilers (the research before this step), so sl-schema's `TO` cast cannot be used on bits members in C.
  - kits/card keeps each file as its GCI bytes in memory (`File::gci`) and writes the whole file to its save at each change (`write_file`), so a view's conversion of the whole file at each write costs no more store traffic than today.
- **Settled here:**
  - **Views** (`memcard.h`):
    - `sl_memcard_desc` gains `const sl_memcard_view* views` and `uint32_t view_count`, at most `SL_MEMCARD_MAX_VIEWS` (16), copied at init with their prefixes:

      ```c
      typedef struct sl_memcard_view {
          const char* prefix; /* the game's files whose names start with this: 1 to 32 bytes */
          void (*to_host)(void* user, const sl_card_dir_entry* entry, const void* console, void* host, uint32_t length);
          void (*to_console)(void* user, const sl_card_dir_entry* entry, const void* host, void* console, uint32_t length);
          void* user;
      } sl_memcard_view;
      ```

    - **Which files.** A view covers the game's own files (its game and maker codes) whose names start with its prefix. Where two cover a name, the longer prefix wins. `sl_memcard_init` refuses with `SL_ERROR_INVALID_ARGUMENT` a prefix that is empty, longer than 32 bytes or given twice, a missing function, or more than 16 views. Another game's public file, and every file no view covers, is read as its bytes, as today.
    - **The host copy.** For each file a view covers, the kit keeps a copy in the host's layout, the file's length. It is made at the file's first read or write: zeroed, then `to_host` from the file's console bytes. It is dropped when the file is deleted, the card is formatted or ejected, or the kit stops, and when a rename moves the file to another view or to none. A rename within one view keeps it. `sl_memcard_set_entry` is a rename when it changes the name or the codes. The entry, the comment and the graphics are the console's bytes, as today.
    - **Reads** of a covered file copy from the host copy, so a part the game reads is in the host's layout however the file was cut.
    - **Writes** of a covered file:
      1. copy the written bytes into the host copy;
      2. start the new console bytes as a copy of the file's console bytes before the write, and call `to_console` over them with the whole host copy;
      3. commit the new console bytes to the store as one change, as every write does.

      On a refusal (`SL_MEMCARD_IO_ERROR`), the host copy and the console bytes are both as they were. A part of the file the game did not write keeps its console bytes, except where the view changes them for the part that was written: a checksum, or a union's member.
    - **Entry changes.** Each change to a covered file's entry that keeps it in its view (`sl_memcard_set_graphics`, `sl_memcard_set_entry`, `sl_memcard_set_permissions` and a rename) calls `to_console` again, with the new entry, over the file's console bytes and the whole host copy, and commits the entry and the bytes as one change. A file with no host copy gets one first, from the entry before the change. A game can write a file before it sets the entry that says where its data starts: Animal Crossing's Famicom save is written with no icon address (`famicom.cpp:906`) and gets its banner and icons at `:952`, and its loader finds the save's header after them (`:1113`). A view whose layout does not depend on the entry gives the same bytes again. A refusal leaves the entry, the bytes and the host copy as they were.
    - **The view's contract,** in memcard.h:
      - Both functions convert the whole file, `length` bytes, the file's blocks times 8 KB. They must not call the kit, and run under its lock on the caller's thread: a game thread, or interrupt context.
      - `entry` is the file's directory entry as it is at the call: its name (`file_name`, 32 bytes, not NUL-terminated), and where its banner, icons and comment are. A game that keeps its data after its graphics finds it where `sl_card_graphics_layout` puts `data`, as the card library's `offsetData`. It is valid only during the call.
      - `to_console` keeps every console byte it does not convert, so the bytes no field names stay as the console wrote them.
      - Converting a file to the host and back gives its console bytes again, so a file read and never written exports as it came.
      - A checksum the game keeps over the file is the view's to carry: valid in the console's bytes exactly when it is valid in the host's.
      - A view converts any bytes, damaged ones included: a value it does not know stays as it is.
    - **Memory.** A host copy that cannot be allocated fails the read or write with `SL_MEMCARD_IO_ERROR`, and the card is as it was.
  - **sl-schema:**
    - **Member paths.** Wherever a schema names a port member (a field, a bits member, a union, `by`), it may be a path: identifiers joined by `.`, with array counts only after the last. `info.chain.used_num` reaches an unnamed structure inside a union member. Two lines may not name the same path.
    - **One C type, several schemas.** Two structures of a schema may name the same port type, so a structure that holds one union member in one place and another elsewhere is two schemas. Animal Crossing's villager memories hold a town's land in the town's villagers and an island's furniture in the islander. Today's parser already allows it; the docs say so, and a test uses it.
    - **A union with one member.** A schema's type may be a union type, its lines paths into one member, for a union whose member is always the same. An array of such unions is then a structure field, as Animal Crossing's month-and-day pairs are.
    - **Unions a member decides:**

      ```
      union <member> <offset> <size> by <member>
      case <value>[,<value>]...
          <field and bits lines>
      else
          <field and bits lines>
      end
      ```

      - The union's member is copied whole, or one case's lines are converted. Lines inside a case take offsets from the union's start, which must lie within its size, and member paths under the union's member. Lines in different cases may overlap; lines in one case may not.
      - `by` names an integer member that a line above the union in the schema converts, whatever its offset. That may be a field, a bits member, or a member of a structure field above, through its schema, such as `base.quest_kind`. It may not be an array or a `ptr`. Both directions read it from the port's structure, so the same value picks the same case both ways.
      - The union's member is not an array. An array of unions is an array of a structure that holds one.
      - A value is an integer, decimal or hexadecimal. It may be negative only when the member is signed in the schema: a signed type, or a signed bits member. No value may be named twice.
      - Without `else`, a value no case names copies the union's bytes as they are, both ways, into the whole union member (`memcpy`, with a static assertion of its size). That is lossless whatever the member, and wrong only for a host read of a value the schema does not know. An `else` with no lines converts nothing.
      - Unions do not nest. A union may hold a structure field whose schema has a union of its own.
    - **Signed bits.** A bits member written `name:<width>s` is signed: it gets its value sign-extended from its top bit in 64-bit arithmetic, as the prototype's form. A width of 64 converts the container as `int64_t`. `to_console` masks it as today.
    - **C bit-fields.** A bits member is assigned a value already in its range, masked when unsigned and sign-extended when signed, through a cast of its own (`TO_BITS`, with the generated prefix as `TO` has):
      - in C++, `TO`'s `static_cast`, so enum members keep working;
      - in C, none, as `__typeof__` cannot name a bit-field.

      The generated source turns off `-Wconversion` and `-Wsign-conversion` around its functions, with `#pragma GCC diagnostic push` and `pop` on GCC and Clang, and warnings C4242 and C4244 with `#pragma warning` on MSVC. A comment says that every bits value is masked or sign-extended into its member. Bits members may then be C bit-fields, in C and in C++; plain integer and enum members keep working.
    - **`update_console`.** For each structure, `int <prefix>_<Name>_update_console(void* dst, const <type>* src)` writes the fields the schema names into the bytes already at `dst`, and keeps every other byte. That covers the padding, the bytes no line names, and the bytes of a case's union that its lines do not name. Structure fields call their own `update_console`. Its result is `to_console`'s: 0 for an offset past 32 bits. `to_console` zeroes the console bytes, then calls it.
    - **`same`.** `struct <Name> size <n> type "<ctype>" same` asserts, in the generated source:
      - that `sizeof(<ctype>)` is the size;
      - that every member a field line or a union names sits at its offset (`offsetof`, member paths included, a case's lines at the union's offset plus theirs);
      - that each field's element is its type's width, or its structure's size, so a `u16` the port declares as two bytes fails.

      A port whose structures are the card's bytes on the host, as Animal Crossing's are, finds a compiler that lays one out otherwise at build time. Bits members have no offset or size of their own, so `same` asserts nothing of them; the fields around them are asserted.
  - **What stays as it is:** the existing grammar, and every output for a schema that uses none of the above, except the pragmas around the functions, bits members cast by `TO_BITS`, and `to_console` calling `update_console` after its `memset`.
- **Files:**
  - `kits/card/include/sonar/card/memcard.h`, `kits/card/src/memcard.cpp`: views;
  - `kits/card/tests/memcard_test.cpp`, `kits/card/tests/memcard_c.c`: the views' cases, and the new desc fields from C;
  - `tools/schema/schema.hpp`, `schema.cpp`, `main.cpp` (usage text): the grammar and the generator;
  - `tests/unit/tools/schema_test.schema`, `schema_test.h`, `schema_test.cpp`, `schema_c.c`: the new structures and cases;
  - `docs/platform.md`, `docs/porting-model.md`, `docs/decisions.md`, `docs/roadmap.md`.
- **Internal interfaces:**
  - In memcard.cpp, `File` gains `sonar::Vector<uint8_t> host` and the index of its view, or none. The kit keeps the views and their prefixes in fixed arrays.
  - In schema.hpp, `Field` gains a `bool is_signed` on each `Bits`; `Struct` gains `bool same`. A union is a `Field` of a new kind, which holds its `by` path, the discriminant's signedness, and its cases, each a list of values and of fields, with an optional `else`.
- **Behavior kept:**
  - A port that gives no views sees no change: reads, writes, the store's bytes and every result are today's.
  - sl-schema's output for today's schemas converts the same bytes: the importer's package and the port's goldens are unchanged.
  - Animal Crossing's port is unchanged in this step, and its ctest passes as it is.
- **Leaves out:**
  - Animal Crossing's views, schemas and cards: 11c.
  - Import and export: 11d.
  - Unions decided by anything but one member's value; a port converts those in its own code after the generated converter, on the bytes the schema leaves.
  - Schemas made from DWARF.
  - `sonar/legacy_endian.h`: a view serves every partial read from the host copy, so no game code reads a console field.
- **Proof:**
  - **`kit_card`,** new cases, on a toy view: a 2-block file whose console layout is a big-endian `u32` at 0, a big-endian `u16` at 0x2000, a 16-bit word-sum checksum at 4 that makes the file's words sum to 0, and holes elsewhere. It is converted by hand-written functions that carry the checksum's validity.
    - "a view's file reads in the host's layout, a part at a time". A GCI made by hand with known big-endian values, put in the store before insert: a read of 512 bytes at 0 gives the `u32` native; a read of 512 at 0x2000 gives the `u16` native, without a read of block 0 first.
    - "a write converts the whole file and keeps the console bytes no field covers". The holes filled with 0xA5 in the console's bytes. A write of block 1 alone, with a new `u16`: the store's GCI holds the new `u16` big-endian, block 0's holes still 0xA5, and a checksum that is valid over the console's words exactly when the host's was. Written again with a wrong host checksum: the console's is wrong too.
    - "a file read and never written exports as it came". Insert, read every block, eject: the store's GCI is byte for byte the one put in.
    - "a file comes back the same after a write, an eject and an insert". Write, eject, insert, read: the fields the game wrote, and zero in the host's holes, as `to_host` leaves them.
    - "which view covers a file": the longer of two prefixes wins. Another game's public file and a file no view covers read as their bytes. A rename within one prefix keeps the host copy: a write, then a rename, then a read gives the write's bytes without another `to_host`, counted by the toy view. A rename to a name no view covers reads the console's bytes. `sl_memcard_set_entry` with another game's codes does the same.
    - "an entry change converts the file again". A second toy view finds its `u16` at the data offset of `sl_card_graphics_layout`. A file is created, written with the `u16` after where its banner and icons will be, then given them by `sl_memcard_set_graphics`: the store's GCI holds the `u16` big-endian at the new offset, and the bytes the first conversion swapped are the written ones again. With the store closed, the set fails with `SL_MEMCARD_IO_ERROR` and the entry and bytes are as they were.
    - "a refused write leaves both copies". The store closed as the existing case does: the write fails with `SL_MEMCARD_IO_ERROR`, a read gives the host bytes from before it, and after a new store the console bytes are those from before it too.
    - "views are checked at init": an empty prefix, a prefix of 33 bytes, a prefix twice, a NULL function and 17 views each give `SL_ERROR_INVALID_ARGUMENT`.
    - `memcard_c.c` fills a desc with one view from C.
  - **`tools_schema`,** new structures in `schema_test.schema` and `schema_test.h`, converted from bytes worked out by hand:
    - member paths into an unnamed structure and into one member of a union;
    - one C type with two schemas, each a different member of its union;
    - a union decided by a `u8` field, by a signed bits member and by a member of a structure field above (`base.kind`): each case's bytes both ways; a value no case names, copied as it is; an `else`;
    - signed bits of widths 1, 3, 5, 12, 32, 63 and 64, in `u8`, `u16`, `u32` and `u64` containers: -1, the most negative value, the most positive and 0, worked by hand both ways;
    - an enum bits member, built as C and as C++;
    - bits members that are C bit-fields, built as C by `schema_c.c` and as C++ by `schema_cxx.cpp`;
    - `update_console` over bytes filled with 0xA5: every field written, and every other byte still 0xA5, those of a case's union that its lines do not name included; `to_console` of the same structure still zeroes them;
    - a `same` structure, `schema_test.h` laying it out as the console does, builds; the generated source holds an `offsetof` and a size assertion for each named member, a case's lines included;
    - a union-typed schema, used as an array of structure fields;
    - parser errors, each naming its line: a path with an empty or invalid part; `by` naming a member below the union, an unknown member, an array, a `ptr` or a structure; a negative value for an unsigned member; a value twice; a case line past the union's size; two lines overlapping in one case; a union inside a case; a union whose member has a count; `case` or `else` outside a union; a union with no `end`; `same` on a structure with a size or type missing.
    - Two runs of `sl-schema` write the same bytes, as today.
  - **Gates:** dev `check-tests`, ci-clang with 0 warnings, clang-format. The port's `ctest` against the new library, with the disc, Dolphin and lavapipe, none skipped: the goldens unchanged.
- **Docs:**
  - **platform.md,** Saves, Two ways to port save code: the paragraph on converting at the copy is replaced by views. kits/card keeps each file in the console's bytes and gives the game the files a view covers in the host's layout, whole or in parts; the view carries checksums. The paragraph on prompts and missing cards stays.
  - **porting-model.md,** Data: member paths, unions a member decides, signed bits, C bit-fields, `update_console` and `same` join the schema paragraph, and the sentence that leaves unions, variable-length data and signed bitfield members to the port's convert code becomes one that leaves it unions decided otherwise and variable-length data. `bits` reads an unsigned field, as today, and its members may now be signed.
  - **decisions.md:** D45, under "Accepted, with rationale": ports that keep the game's card code convert at the card, through `kits/card`'s views, rather than at each copy in the game's code. The rationale is Animal Crossing's 57 sites and its partial reads. The alternative was converting at each copy (platform.md's old paragraph), or a wrapper around the card library's reads, which partial reads defeat.
  - **roadmap.md:**
    - row 11b done, and "Steps 2a to 7h, 9a, 9b, 11a and 11b are specified";
    - M6's Saves line: "The game's card code is kept, and kits/card's views convert its files at the card, so saves import from and export to Dolphin."

#### Step 11c: Animal Crossing's saves

- **Does:** gives Animal Crossing's `--window` memory cards that keep its towns, passports and gift letters in the console's bytes. The game's 7,280 lines of card code stay as they are. It has two halves:
  - **sonarlib, for any port:**
    - **Card slots as settings.** `sl_memcard_settings_bind` gives `kits/card`'s two slots a setting each, so a player picks the card in each slot, keeps it across runs and changes it in the overlay. A change pulls the slot's card and puts the new one in, as a hand at the console did.
    - **A schema's coverage, from DWARF.** `sonar_add_schema_check` adds a test that reads a port's own debug information. It fails when a schema leaves out a member of the C types it converts, gives one a different width or count, or names a bit-field run in a different order or width. It is checked against the port's DWARF, not the game's: the port's build has DWARF for every type the game saves.
  - **The port:**
    - **Views** of its three kinds of card file (town, passport, gift letters), written with sl-schema from the game's headers. They carry every checksum both ways.
    - **The dates as words.** The views convert the game's saved date union as the `u16` number it holds, which on the host is the console's number since the port's pun fix.
    - **The banners and icons** the game copies onto the card, imported in the host's layout.
    - **Under `--window`, cards in the player's saves:** slot A holds `card-a` until the player picks another, and slot B is empty.
- **Why:**
  - Step 11a gave `--window` the player's directories. With no card in either slot, nothing the player does in a town survives the run. Today the port puts no card in either slot: only the adapter's test calls `ac_card_insert`.
  - Step 11b's views convert a file at the card, so the game's card code reads its structures straight off the card buffer as it did on the console. What 11b leaves to a port is the layouts. Animal Crossing's town file holds two 0x242A0-byte `Save_t`s. Its three kinds of file hold 107 named structure and union types, 12 more declared inside another, and 67 bit-fields (gdb on the port's build). A schema written by hand from the headers is reviewable. The compiler checks every offset it names (`same`). Nothing checks what it leaves out, and a `u16` left out reads byte-swapped on the host with no error. The DWARF check closes that.
  - Picking the card is a choice for every port on `kits/card`. Pulling a card is a hardware event: on the console it raised the card's interrupt whatever the game was doing. So the kit does it, from the settings, in interrupt context, rather than each port doing it in its own code.
  - Some of the game's dates have two views of the same bytes, a number and its month and day. Port 517134bc ("Read packed dates, colors, flags and doubles as the console does") reversed the bytes under `SONAR_PORT`, so the number is the console's and dates compare as there. So a saved date is a number to convert, and its bytes on the host are not the console's bytes: a view that copied them as bytes would swap its month and day.
- **Read in the source,** with every fact named in `port/NOTES.md`, Saves, in this step:
  - **The town file, `DobutsunomoriP_MURA`,** 0x72000 bytes, and `DobutsunomoriP_MURA_d`, its name until a save completes (`m_card.c:1526-1527`, created at 3075 and renamed at 3574-3584):
    - `[0, 0x26000)` holds the others, from `mCD_get_offset` (1758-1771):
      - 0x0000: the comment (64 bytes), banner (0xE00) and icon (0x600);
      - 0x1440: the land protect code, `u16[4]`. `mCD_CheckProtectCode` compares its words natively with 0x3C1C and the rest (1907-1911, read at 2286). No C type of the game lays this header out: `OthersSave_c` and `mCD_others_c` (`m_card.h`) are not its layout and are not in the port's DWARF;
      - 0x1448: zero;
      - keep_mail at 0x1460 (0xBAC0), keep_original at 0xCF20 (0xCCA0) and keep_diary at 0x19BC0 (0xBA20), each with a checksum at +0 over its whole aligned size. The structures are smaller: on the host `sizeof` is 0xBAA4, 0xCCA0 and 0xBA02, as `ATTRIBUTE_ALIGN` after a typedef does not pad there (gdb). The rest of each aligned size is padding inside the checksum's range;
      - zero from 0x255E0.
    - `[0x26000, 0x4C000)` and `[0x4C000, 0x72000)` hold the main and backup `Save_t`, each 0x242A0 bytes then padding. Each region's checksum, at +0x12, is over 0x26000 bytes.
  - **The passport, `DobutsunomoriP_PL_<n>`,** 0x6000 bytes:
    - 0x0000: the comment, banner and eight icons;
    - 0x3040: `mCD_foreigner_c` (0x2E20), its checksum at +0 over 0x2E20;
    - zero from 0x5E60.
  - **The gift letters, `DobutsunomoriP_Omake_*`,** 0x2000 bytes:
    - 0x0000: the header graphics;
    - 0x1440: `PresentSave_c`. Its checksum, at +0, makes the whole file's words sum to 0, the graphics included (2707-2709, 2901-2902).
  - **The checksums** are `mFRm_ReturnCheckSum` and `mFRm_GetFlatCheckSum` (`m_flashrom.c:110-144`): a 16-bit sum of the region's 16-bit words, which the game tests only for 0. Every byte of a region counts, padding and graphics included. Swapped words and carries across bytes mean the host's sum is not the console's swapped, so each direction computes its own.
    - Erasing a town (`mCD_EraseLand_bg_set_data`, 4025-4045) writes a region whose checksum is 0 and whose sum is not. The game's readers refuse it. Most test the sum first (3106, 3134, 4989, 5046, 5614, 5981, 6748, 6805, 6981), and three test its code first (3827, 4228, 7202).
  - **The game reads a region whose checksum is bad.** `mCD_CheckThisLandSlot` (2341-2376) reads a region's land info with no checksum test.
  - **Partial reads:** 0x200 bytes of a region (2613-2632) and `CARD_WORKAREA_SIZE` of each region (2351-2354). 11b's views serve each from the host copy. The others are read whole, 0x26000 bytes (`mCD_load_file` with `mCD_FILE_SAVE_MISC`, 2285 and the table at 1539-1548), and 2286 tests the protect code in them.
  - **Unions inside the files**, and what decides each:
    - `mQst_errand_info_u`: the signed 3-bit `errand_type` beside it. CHAIN (1) and FIRST_JOB (2) each have an arm; NONE (0) has neither (`m_quest.h:145-182`). Both arms begin with the same two `AnmPersonalID_c`, and differ only from +0x1C. Whether a NONE errand's bytes are always zero is not known.
    - `mQst_contest_info_u`: the contest's `s8 type` at +0x22 names the arm, FLOWER or LETTER (`ac_quest_talk_init.c:868`, 879). The letter arm (`u8 score; u16 present`) covers the flower arm's one byte, so converting the letter arm is right for both.
    - `memuni_u` and `anmuni_u` in each villager's memories: the land arm in a town's villagers and in a passport's `remove_animal`, and the island arm in the islander (`m_npc.h:171-192`). The game picks the arm by the villager's grow type (`mNpc_CheckIslandAnimal`, `m_npc.c:6570-6598`). A town takes villagers only of the starter and move-in types (2379, 2411, 4313), and the island only of the islander type (5166, 5477), so a villager's position gives the arm the game's test gives.
    - `mEv_special_u`: the `u32 kind` beside it, SHOP 0 to GYPSY 5. 0xFFFFFFFF is none, with the union zeroed (`m_event.c:35-39`).
    - `mEv_weekly_u`: only its `kabu_peddler` arm is ever reached.
    - The event save areas, `event_save_common.area[5]`: `int data[11]` read through a structure cast that `(info.type, info.id)` picks, while bit i of `area_use_bitfield` is set (`m_event.c:2267-2357`). The structures hold `int`, `u16`, `s16`, `u8`, `f32`, `mActor_name_t`, `PersonalID_c` and `lbRTC_ymd_c` members (`mEv_place_data_c`, the ghost's at `ac_ev_ghost.c:118`, `ac_event_manager.c:4042`).
      - Reserving an area rewrites its `info` and zeroes its `data`, so `(type, id)` always names the layout in it.
      - Some areas are read through more than one cast. KK Slider's, `(KK_SLIDER, 10)`, is `aNTT_event_save_c` (`ac_npc_totakeke.h:72-78`). `m_kankyo.c:2269` reads it as `s16*` at +0, `_00`, and `m_camera2.c:2528` as a `u16` at +2, `bitfield`, so the reads agree with it. The table names one structure per pair, and NOTES lists the other casts of each.
    - `leaflet_recipient_flags`: two `s16`. Its one raw write, `0x000F000F`, has equal halves.
  - **Bit-fields:** 67 declarations in the files' types, in `u8` and 16-bit containers, two of them signed (`m_quest.h:181-182`).
    - The console's compiler allocates from the most significant bit (the console's objects, `mQst_CopyQuestInfo` and `mSP_GetShopLevel`).
    - `mQst_base_c`'s bit-fields are declared `u32` but fill 16 bits, and `time_limit` sits at +2 on both compilers. So the container is 16 bits.
    - `bridge_flags` is already reordered under `SONAR_PORT` so its raw byte is the console's (`m_event.h:654-667`); it is copied as it is.
  - **Other widths:** `u64` and `OSTime` (`ftr_switch`, `saved_town_tune`, `melody`, `time_delta`, `travel_hard_time`); `lbRTC_time_c`, whose only multi-byte member is the `u16` year; `f32`, only in the event areas. No saved type holds a pointer.
  - **The dates.** `mEv_MonthDay_u` gives a `u16` and its two bytes as two views of the same storage. The game builds it both ways, as `mEv_MonthDay(m, d)` = `m << 8 | d` and through `.month` and `.day`, and compares the numbers. Since port 517134bc its bytes are in reverse order on the host (`m_event.h`, NOTES, The edits on the path), so the number is the console's.
    - `mEv_schedule_date_u` and `mEv_ymdh_u` are in no saved type. The first is only in the static schedule table, and the second only in locals (`m_event.c:852-854`, `ac_event_manager.c:4460`). A gdb walk of the six top types finds `mEv_MonthDay_u` only in `mEv_info_c`, at +4 and +6.

    The saved dates:
    - `event_save_common.dates[8]`, `last_date`, `valentines_day_date`, `white_day_date`, `ghost_day` and `bridge_day`, plain `u16`, `int` and `u32` that hold those numbers;
    - each event area's `info.start_date` and `info.end_date`, `mEv_MonthDay_u`.

    `lbRTC_ymd_c` (`renew_time`) is a structure of a `u16` year and two bytes, with no other view, and converts by its fields.
  - **An overrun the console survived.** The travel read copies keep_original, 0xCCA0 bytes, into `l_keepDiary`, a union of 0xC000 (`m_card.c:6058-6061`, 6086-6092, marked `@BUG` and compiled, as the port defines no `BUGFIXES`). On the host it writes 0xCA0 bytes past the union into whatever the host's linker put after it.
  - **Banners and icons.** `mCD_set_bti_data` (`m_card_bti.c_inc:1-38`) reads a `.bti`'s `CResTIMG` header, then copies texels and palette onto the card buffer as they are. The resources are the 41 `.bti` files of `forest_2nd.arc` that `jsyswrap.cpp:412-452` names. Their only readers are in `m_card.c`. The importer leaves them in the console's order (NOTES, `forest_2nd.arc`), so on the host the header's `u32` offsets read byte-swapped.
  - **Files no view covers.** The Famicom save `DobutsunomoriP_F_SAVE` and the NES ROMs `DobutsunomoriP_F_<x>`:
    - Their checksum is an 8-bit byte sum, the same in either order.
    - The save's header sits at the directory entry's data offset (`famicom.cpp:1113`).
    - `famicom_nesinfo.cpp:741-742` writes a native `u32` into the NES save bytes, and the save's header has a `u16 size` (`famicom.h:73`) read natively at `famicom.cpp:157`.
    - The ROMs are never written.
  - **Threads.** `run_tick_boundary` applies tick settings and runs their watches on the thread that drives the tick (`runtime_api.cpp:166-171`), outside the settings lock (`settings_api.cpp:49-61`).
    - Under the host clock that is the tick thread, the port's game thread `main` in its retrace wait, which still holds its CPU token (`runtime.cpp:179-202`). A raise there dispatches the interrupt at once, inside the watch, as any raise on a game thread does (`cpu.cpp:304-306`, 687-688).
    - Under a virtual clock, and in the real-time driver's step, the tick hook runs in a CPU hold (`runtime.cpp:191`). A raise there waits for the CPU's next dispatch, which comes after the tick hook (`runtime.cpp:193-197`).
    - A dispatch runs every interrupt raised meanwhile before it returns (`cpu.cpp:370-416`).
    - Loading a settings file applies its tick settings at once and runs their watches on the loading thread (`settings.cpp:540-557`). Registering a setting runs no watch.
    - `sl_os_irq_raise` is for any thread (`os.h`). The save store is for any thread (`fs.h`).
    - `deliver` takes each slot's completion and detach callback under the kit's lock and calls them outside it (`memcard.cpp:483-504`). The kit's comment says it never holds its lock across a call into core os (`memcard.cpp:2-4`), but it reads the time under it: `now_seconds` dates the entry in create, write, rename and set status (`memcard.cpp:86`, 413, 953, 1037, 1113, 1157), and `new_serial` makes the serial of a card that insert or format formats (213-224, from 303 and 879). On a game thread `sl_os_ticks` is a dispatch point (`cpu.cpp:939-947`): it runs the interrupts pending, the kit's own among them, whose handler takes the kit's lock, and passes the token to a ready thread of higher priority (`handoff`, `cpu.cpp:293-325`), which may call the kit. Under the host clock a change raised on a thread that does not hold the CPU, as by a settings file loaded there, is pending until such a point on the game thread. A virtual clock delivers interrupts only at `sl_os_irq_dispatch` (`os.h:87`, `deliverable` at `cpu.cpp:32-34`), so there `sl_os_ticks` only passes the token. `sl_memcard_init` also creates the kit's interrupt under the lock (`sl_os_irq_create`, which takes core os's lock and dispatches nothing, `cpu.cpp:634-653`).
- **Found by a prototype:**
  - gdb's Python API (18.1 here) on the port's `RelWithDebInfo` build reads `Save_t` from the DWARF: size 0x242A0, members, arrays and the host bit positions (`mQst_base_c`'s six bit-fields at host bits 0, 2, 8, 9, 13 and 14 with widths 2, 6, 1, 4, 1 and 2).
  - gdb's `Type.is_signed` raises on a type that is not a scalar, so the check asks only of integers and enums.
  - A walk of a type's fields, with unnamed members taken as their parent's, gives each member's path, offset, size, element counts and, for a bit-field, its host bit position, width and signedness: `mQst_errand_c`'s `pockets_idx:5` and `errand_type:3` read signed, at host bits 336 and 341.
  - An unnamed union under a typedef prints as `union {...}` once its typedefs are stripped, while the member's declared type keeps the typedef's name. `gdb.lookup_type(<the schema's C type>)` compared with `==` after `strip_typedefs()` tells `mQst_errand_info_u` from `mQst_contest_info_u`, so the check compares types, never names.
  - The rest is for this step's build to prototype first: the cost of converting a whole town file (below). The date fix is port 517134bc, whose goldens and play line were unchanged.
- **Settled here:**
  - **Card slots as settings** (`kits/card`, `memcard.h`):
    - `sl_result sl_memcard_settings_bind(const char* default_a, const char* default_b)` registers `kit.card.slot_a` and `kit.card.slot_b`:
      - string, `SL_SETTING_APPLY_TICK`, labelled "Memory card in slot A" and "Memory card in slot B";
      - the value is a card's name in the kit's store, empty for no card;
      - the defaults are the arguments, NULL meaning empty.
    - **While the kit is stopped,** a change only sets the value. `sl_memcard_init` puts in the cards the settings name.
    - **While it runs,** a change marks its slot and raises the kit's interrupt (`memory card`, the one that delivers completions). In interrupt context, after the completions it delivers:
      1. Under the kit's lock, it takes the marks. It ejects each marked slot's card, as `sl_memcard_eject` does. It then inserts each marked slot's named card as `sl_memcard_insert` does, at 16 Mbit when the store does not hold it.
      2. Outside the lock, each detach callback the ejects set runs with `SL_MEMCARD_NO_CARD`, in slot order, in the same interrupt.

      Ejecting all first lets one change exchange the two slots' cards. A completion pending when the interrupt runs is delivered before the swap, with its card's result, as a transfer that finished before the hand pulled the card. One that a game thread finishes while the interrupt runs is delivered by the next run, with its own result. Only a change marks a slot, so a refused name is not tried again until the player changes it.
    - **The watch,** on whatever thread runs it, runs for a change of either setting.
      - Before it takes the kit's lock, it reads both slots' settings whole, each by its length from `sl_settings_get_string` and then its value, again if it grew meanwhile.
      - Under the lock, it marks each slot whose setting differs from the name the kit last took for it, and that name becomes the one taken. `sl_memcard_init` takes each setting as it reads it, under the kit's lock: a change applied meanwhile is read by init, or its watch waits for the lock, finds the kit started and marks it. Nothing holds the settings' lock while it takes the kit's.
      - After releasing the lock, it raises the interrupt if it marked a slot.

      A tick boundary applies every pending setting before it runs any watch (`settings_api.cpp:125-134`). So the first watch of a change that names both slots marks both, under either clock, and the next watch marks none. Under a host clock the swap may run inside the first watch, as the console's card interrupt came whatever its CPU did. Were each watch to mark only its own slot, the host clock's swap would run before the second slot changed, and an exchange would find its card still in the other slot.
    - **Refused names.** A name that is not a card name (1 to 59 characters of a-z, 0-9, `_` and `-`, not ending in `-f` and three digits), a name the other slot holds after the ejects, or an insert that fails leaves the slot empty. The kit logs a warning, `slot <A|B>: "<name>" <why>; the slot is left empty`, and the setting keeps the player's text. `<why>` is `is not a card name`, `is in the other slot`, or `cannot be read: <sl_result_string of the insert's result>`. A longer name is not a card name, and is logged cut to its first 59 characters and `...`. An empty name is no card, and is not logged.
    - **A card name never ends in `-f` and three digits.** Such a name reads as a file save of the card its start names: card `x`'s file save 1 is `x-f001` (`memcard.h:19-21`; `collect_file_save`, `memcard.cpp:233-249`), and formatting it writes a header over that file. A player can now type one. `valid_card_name` refuses it, so `sl_memcard_insert` gives `SL_ERROR_INVALID_ARGUMENT` for it, as for any name that is not a card name, and `memcard.h` says so.
    - **The time before the lock.** Each call that dates an entry (create, write, rename, set status) or may format a card (`sl_memcard_insert`, `sl_memcard_format`, and the swap in the kit's interrupt) reads `sl_os_ticks` before it takes the kit's lock, and so does `sl_memcard_init`, whose slots may be formatted as it fills them. Init creates the kit's interrupt before its lock too, and destroys it when init then fails. So the lock is never held across a call into core os, as `memcard.cpp:2-4` says. An interrupt pending when the game makes such a call is dispatched at that read, before the call takes the lock. Calls that date nothing read no time, as today.
    - A card the store holds with a damaged header goes in as `sl_memcard_insert` puts it in, broken, as the game would find it on the console. That is not a refusal.
    - **Results and lifetime,** as `sl_audio_settings_bind` (`audio_api.cpp:863-882`):
      - `SL_ERROR_NOT_INITIALIZED` before `sl_init`.
      - Each key is registered unless the settings hold it, so a later call changes no default. The watch is taken out and put back, so it is installed once.
      - A registration's error, or the watch's `SL_ERROR_BUSY` when the settings hold 16 watches, as it comes.
      - `sl_shutdown` forgets settings and watches, so a bind after the next `sl_init` registers again.
      - Main thread.
    - **When to bind.** Before `sl_memcard_init`. A bind while the kit runs changes no slot. Since init took neither name, the next change of either setting puts in the cards both name.
    - **`sl_memcard_init`** reads each slot's setting as it is in effect. A change still pending reaches the slots at the tick boundary that applies it, as any change does. A refused name leaves its slot empty and is logged as above, and init still returns `SL_OK`. Without a bind, or before `sl_init`, `sl_settings_find` finds neither key, and init leaves both slots empty as today.
    - `sl_memcard_shutdown` clears the marks with the slots.
    - **`sl_memcard_get_card`.** The window line and the overlay need the card in each slot, which no call gives today. `int32_t sl_memcard_get_card(uint32_t slot, char name[SL_MEMCARD_CARD_NAME_MAX + 1])` copies the slot's card's name and returns `SL_MEMCARD_READY`. With no card it writes `""` and returns `SL_MEMCARD_NO_CARD`. It returns `SL_MEMCARD_NO_CARD` too for a slot past the last and before init. It may be called from any thread. `SL_MEMCARD_CARD_NAME_MAX` is 59, the kit's limit (`SL_SAVE_MAX_NAME - 5`), and `memcard.cpp` uses it.
    - `sl_memcard_insert` and `sl_memcard_eject` stay game-thread calls. The swap is the kit's own work in its interrupt. Under a virtual clock a change reaches the game at the same point in every run: the CPU's first dispatch after the tick boundary that applies it.
  - **Schema coverage** (`tools/schema`, `cmake/SonarTools.cmake`):
    - `sl-schema --describe <schema>` writes the schema as the parser read it.
      - For each structure, its name, size, C type and `same`.
      - Then one line for each field, bits line, union, `case` and `else`, each with its schema line number.
      - A line gives its member path, offset, element size and counts, and a structure field's schema.
      - Offsets are from the structure's start, a case's lines included, as the parser keeps them.
      - A bits line gives its container and its members in order, each with its width and sign.
      - A union gives its `by` path, and each case its values.
      - `ptr` fields give their policy.

      The format is the tool's, documented in its usage text, and read only by the check. The parser keeps a line number on each field and case for it. `generate` is unchanged.
    - `tools/schema/dwarf_check.py` runs in gdb's Python (`gdb -batch -nx -x`) on a binary with DWARF and a description.
      - It checks each `same` structure. A structure without `same` widens and narrows by design (porting-model.md, Data), so it is not checked.
      - A schema with no `same` structure fails.
      - It prints how many structures it checked.

      For each checked structure, it looks up the C type the schema names with `gdb.lookup_type`. It fails, naming the schema line and the C member, when the type is not found or:
      - a member is named by no line, through unnamed members and member paths alike. The exceptions are a member inside a union that a `union` line converts, or whose one arm the schema names, and a member listed as the port's (below);
      - a field's element size or counts differ from the member's;
      - a structure field's schema names a C type other than the member's;
      - a bits line's members are not one run of bit-fields in declaration order, with the DWARF's widths and signedness, inside the line's container;
      - two lines name one member.
    - Holes and trailing padding are not members, so no line names them.
    - `sonar_add_schema_check(<test> <schema> TARGET <target> [PORT_CONVERTS <ctype>.<path>...])` adds a test that runs the check on the target's file, registered as the port's other tests are. `PORT_CONVERTS` lists the members the port converts in its own code, which the check skips. A listed member the type does not have fails.
    - **Where gdb is missing.** At configure time it looks for gdb (`find_program`) and for gdb's Python. Without either it adds no test and prints a configure message naming the test and what is missing. A test that is not added is not counted by `check-tests`, which fails a skipped test (`check_tests.cmake:28-41`). No test uses ctest's skip code.
    - **Without DWARF.** A file with no DWARF for a type the schema names fails. The message names the type and says the build needs debug information (Debug or RelWithDebInfo). The port builds RelWithDebInfo unless told otherwise (`port/CMakeLists.txt:8-9`).
  - **The views** (`port/adapter/ac_saves.c`, registered by `CARDInit` in `sl_memcard_desc.views`):
    - `DobutsunomoriP_MURA` covers the town file under both its names, so the rename keeps the host copy. `DobutsunomoriP_PL_` covers passports and `DobutsunomoriP_Omake_` covers gift letters.
    - The converters are generated by `sonar_add_schema` from `port/adapter/ac_saves.schema`. They are written from the game's headers with every structure `same`, since the port's structures are the card's bytes on the host. The town's `Save_t`, the three keep structures, `mCD_foreigner_c` and `PresentSave_c` are its top structures.
      - A schema structure's size is the C type's `sizeof` on the host, which `same` asserts: 0xBAA4 for keep_mail and 0xBA02 for keep_diary.
      - The rest of each keep region, to its aligned size, is padding the view copies as it is. The checksum covers it.
    - **What converts:**
      - Every integer converts as its width. `u64` and `OSTime` are 8 bytes, `f32` is 4 bytes, and `char` text and `u8` arrays are bytes.
      - Bit-fields are `bits` lines over their console containers, the two signed ones with `s`. `mQst_base_c`'s container is 16 bits. `bridge_flags` is bytes.
      - The comment, banner and icons, the zeros between regions and the padding after each region's structure are copied as they are both ways. The holes inside structures read as zero on the host, as `from_console` leaves them, and keep their console bytes on the card, as `update_console` does. The checksums' carry covers both.
      - The others' header, `[0, 0x1460)`, is bytes but for the protect code. `ac_saves.c` converts its four `u16` at 0x1440, as no C type lays the header out.
      - Every region converts by its offset whatever its contents. A region with a bad checksum, an erased one or one of zeros converts the same way, so the game reads it as it did on the console.
    - **The unions:**
      - The errand info is `union ... by errand_type`. `case 0,1` is the chain arm and `case 2` the first-job arm, with no `else`. Another value of the signed 3-bit field, one the game never sets, copies the union's bytes as they are. A case and an `else` cannot both name the chain arm, since sl-schema refuses two lines naming one member (`schema.cpp:248-257`).
      - The chain arm covers the prefix both arms share, so an errand NONE that the game later makes a chain or a first job keeps its ids, and zeros convert to zeros.
      - The contest info is always the letter arm, and weekly always `kabu_peddler`.
      - The special event is `by kind`, cases 0 to 5. None (0xFFFFFFFF) has no case, so its zeros are copied.
      - The villager memories: the schema has two of `Animal_c` and of `Anmmem_c`, with the land arm for `animals[15]` and the passport's `remove_animal`, and the island arm for `island.animal`.
      - `leaflet_recipient_flags` is its two `s16`.
    - **The event save areas** are the port's, in `ac_saves.c`, after the generated converter, and named to the check by `PORT_CONVERTS`:
      - For each area whose `area_use_bitfield` bit is set, `data` converts by the structure `(info.type, info.id)` picks, from a table in `ac_saves.c` built from the game's `mEv_get_save_area` and `mEv_reserve_save_area` call sites, as `NOTES.md` lists them. Id 119 is `mEv_place_data_c` for any type, and id 15 `aSNMgr_event_save_c` for a map type.
      - A pair the table does not name converts as `int[11]`, and the port logs it once per run.
      - An area whose bit is clear is copied as it is.
      - Both directions read the bit and the pair from the host structure, so one value picks one layout both ways.
      - A test asserts that every structure the table names fits in `data`'s 44 bytes.
      - Each structure's members convert by their types, as the schema's do: `int` and `mActor_name_t` by width, `PersonalID_c` and `lbRTC_ymd_c` by their fields. Each is a structure of `ac_saves.schema` that no top structure reaches, and `ac_saves.c` calls its converter on `data`.
    - **The checksums** carry the console's sum, never 0:
      - `to_host` computes S, the big-endian sum of the console region, converts, then sets the host checksum so the host's native sum is S;
      - `to_console` computes H, the native sum of the host region, converts with `update_console`, then sets the console checksum so the big-endian sum is H.
      - So a valid region is valid both ways, a bad one stays bad by the same amount, an erased region keeps its non-zero sum, and a round trip gives the console's checksum again.
      - The regions are both `Save_t` regions at +0x12 over 0x26000, each keep structure at +0 over its aligned size, the passport's foreigner at +0 over 0x2E20, and the gift letters at 0x1440 over the whole 0x2000.
    - **Cost.** The game writes a town save a sector at a time (`mCD_write_comp_bg`, 602-630). It reads each sector and writes those that differ. With 11b's views each write converts the whole 0x72000-byte host copy to the console's layout, and reads convert nothing.
      - The build measures one whole-town conversion each way.
      - It also measures the most a save does: a new town file's 57 sectors, each read and then written through `CARDRead` and `CARDWrite` in `mCD_write_comp_bg`'s order. If a save's conversions together take over 50 ms, the build proposes a fix before going on. One fix is converting only the regions whose host bytes changed.
  - **The dates.** The schemas convert `mEv_MonthDay_u` as its `u16` arm, never as its bytes. On the host that arm holds the console's number (port 517134bc, whose `ac_bitfield_views` test pins the union's views against the console's), so a byte swap of the number gives the console's bytes, month first. A saved type that came to hold `mEv_schedule_date_u` or `mEv_ymdh_u` would convert its `u32` arm the same way. The DWARF check sees the union's arms; the schema's choice of arm is one of the choices it reviews by hand (D46).
  - **The keep diary's overrun.** Under `SONAR_PORT`, `l_keepDiary`'s buffer is `mCD_ALIGN_SECTORSIZE(sizeof(mCD_keep_original_c))`, with a `/* sonarlib port: ... */` comment and a NOTES line, as port 2274d3d2 did for `mFont_UnintToString`. The copy then stays inside its union. What the console's bytes past the union were overwritten with is not reproduced.
  - **Banners and icons.** `ac-import` converts the `CResTIMG` header of each of `forest_2nd.arc`'s 41 `.bti` files to the host's order, by a schema structure in `ac.schema` with `same`.
    - The rules name the 41 files exactly, as today's rules name theirs (`import.cpp:21-32`), from `jsyswrap.cpp:412-452`.
    - The texels and palettes keep the console's bytes, which is what the card holds, so the views copy them as they are.
    - The disc test counts 41 converted headers.
    - The package changes, so `ac::importer_version` goes to 3 (`import.hpp:13`, and `main.c`'s mount). A package from before this step is refused with the message to import again. An old package would hand `mCD_set_bti_data` offsets in the console's order.
  - **The port, under `--window`:**
    - After `sl_fs_init`, it opens a save store on `user:saves` (`sl_save_store_open` with a NULL path, two backups) and gives it to `ac_card_set_store`.
    - It calls `sl_memcard_settings_bind("card-a", NULL)` after `sl_input_settings_bind` and before `check_assignments` (`main.c:716-725`), so `--set` can name the slots.
    - The port's overlay page:
      - Its Files section gains the saves directory's host path, a text line as the others are.
      - A section "Memory cards" holds the two slots as setting items, which edit them. The item's widget marks them as changing the simulation (`settings_page.cpp:102`), since a slot change applies at the tick boundary. sonarlib's Settings page lists only `sonar.*` keys (`settings_page.cpp:148`), so this page is where the player changes them.
      - A page's text is copied when it is added (`ui.h`), so the page does not show which card a slot holds once a name is refused. That waits for the Saves page.
    - The window line gains `cards <A> <B>`, each slot's card from `sl_memcard_get_card`, or `-` for none.
    - `ac_card_insert`, `ac_card_eject` and the waiting cards stay for the adapter's tests.
    - Headless runs open no store and bind nothing: no card in either slot, as today.
    - The text that says the cards stay in memory goes: `main.c`'s comment at `start_fs` (302-304) and NOTES' "What runs silent or does nothing" (446).
- **Files:**
  - sonarlib:
    - `kits/card/include/sonar/card/memcard.h`, `kits/card/src/memcard.cpp`: the settings bind and the swap in the kit's interrupt;
    - `kits/card/tests/memcard_test.cpp`: its cases;
    - `tools/schema/main.cpp`, `schema.cpp`, `schema.hpp`: `--describe`;
    - `tools/schema/dwarf_check.py`, `cmake/SonarTools.cmake`: the check and `sonar_add_schema_check`;
    - `tests/unit/tools/`: `schema_check.h`, `schema_check.schema` and the check's test binary built with `-g` from them, and the bad schemas. `schema_test.schema` widens on purpose and is not a `same` schema, so it is not the check's;
    - `docs/platform.md`, `docs/porting-model.md`, `docs/decisions.md`, `docs/roadmap.md`.
  - The port:
    - `port/adapter/ac_saves.schema`, `port/adapter/ac_saves.c`, `port/adapter/ac_port.h`, `port/adapter/dolphin_card.c`, `port/adapter/main.c`;
    - `src/game/m_card.c` (`l_keepDiary`);
    - `port/importer/ac.schema`, `port/importer/import.cpp`, `port/importer/import.hpp`, `port/importer/archive.cpp`;
    - `port/tests/save_views_test.c`, `port/tests/card_port_test.c`, `port/tests/import_disc_test.cpp`, `port/tests/window_test.cmake`, `port/CMakeLists.txt`;
    - `port/README.md`, `port/NOTES.md`.
- **Internal interfaces:**
  - In memcard.cpp, `Slot` gains the name its setting wants and a mark, set by the settings watch under the kit's lock and taken by `deliver`.
  - `ac_saves.c` exports `void ac_saves_views(const sl_memcard_view** views, uint32_t* count)` for `CARDInit`, and the three views' functions for `save_views_test.c`.
- **Behavior kept:**
  - A port that does not bind sees no change in `kits/card`, but for two fixes: a card name ending in `-f` and three digits is refused, and an interrupt pending at a call that dates an entry or formats a card is dispatched before the call takes the kit's lock, where it was dispatched under it. The kit's existing tests pass as they are: none names a card so.
  - `sl-schema`'s output for every schema is today's: `--describe` writes nothing else.
  - Headless runs of the port: `ac_port_play`'s, `ac_port_diff`'s and `ac_port_measure`'s lines are the port's before this step, and the goldens are unchanged.
  - The game's card code, apart from `l_keepDiary`'s size under `SONAR_PORT`.
- **Leaves out:**
  - The overlay's Saves page (`sl_ui_set_save_store`). It writes the store directly, under an inserted card, which the kit does not expect. A page that shows a card's files needs 11d's store API, and comes with the overlay's import and export, after 11d.
  - A town played, saved and loaded after a restart in `--window`: before Start no input reaches the game in a test. That moves to 9f's replays. Until then the user plays it.
  - Famicom saves and NES ROMs: no view covers them, so they are their bytes. That is right for the ROMs and for the save's checksum. Their facts, among them the native `u32` and the data offset, are NOTES', Saves.
  - Gift letter files from outside the game, and the GameCube Game Boy Advance link.
  - Import and export with Dolphin: 11d.
- **Proof:**
  - **`kit_card`,** new cases:
    - "the slots follow their settings". Bound with `card-a` and none, before init: init puts `card-a` in slot A and nothing in B. Setting slot B to `card-b`: after the next tick boundary and interrupt dispatch, slot B probes a 16-Mbit card, and the store holds `card-b`. Setting slot A to `card-b`: slot A is left empty, logged. Slot A to empty: a mounted card's detach callback runs with `SL_MEMCARD_NO_CARD`, in interrupt context.
    - "a refused name leaves the slot empty": `Card A`, 60 characters, `card-f001` and an empty string each leave slot A empty, and only the first three are logged. `sl_memcard_insert` refuses `card-f001` with `SL_ERROR_INVALID_ARGUMENT`, and takes `card-f01`, `card-fun` and `card-f0001`. A tick with no change tries none of them again.
    - "one change exchanges the two cards": with `card-a` in A and `card-b` in B, setting both at one tick boundary leaves `card-b` in A and `card-a` in B, each card's files as they were. The case runs under a virtual clock and again under the host clock, where the test's thread holds its CPU token at the boundary as the port's game thread does, so the swap runs inside the watch.
    - "a long name is logged by its start": a name of 80 characters leaves the slot empty, and the log shows its first 59 characters and `...`.
    - "a change pending at a card call is delivered before its lock": under the host clock, with the test's thread holding its CPU token as the port's game thread does, slot B's change loaded from a settings text on another thread, then a write on slot A and then a format of slot A from the test's thread, with interrupts enabled. Each completes, the change is delivered at the first one's time read, before it takes the lock, and slot B holds its new card. Holding the lock across the read, as before, deadlocks this case.
    - "a completion pending at a swap is delivered first": a write with a callback, then a change of its slot before the interrupt is dispatched: the callback gets the write's result, and the store's old card holds the write; the detach callback follows.
  - **`tools_schema_check`:** the check passes on `schema_check.schema` against its `-g` build. Its structures are all `same`: an unnamed structure, a union with one arm named, a `union ... by`, an array, a structure field, and bits lines over C bit-fields, one of them signed. It fails, naming the line and the member, on schemas each with one fault:
    - a member left out;
    - a member inside an unnamed structure left out;
    - a `u16` named `u32`;
    - an array count short by one;
    - a bits line in another order, or with a width off by one;
    - a signed bit-field named unsigned;
    - a structure field whose schema names another type.
    - With `PORT_CONVERTS` naming the left-out member, it passes. Naming a member the type does not have fails.
    - A schema with no `same` structure fails.
    - `sl-schema --describe` of `schema_test.schema` is checked against a file worked out by hand. `sl-schema`'s generated output for every schema in the tests is unchanged, by the existing cases.
  - **`ac_save_schema_check`** (`sonar_add_schema_check` on `ac_port`, with the event areas' `data` as the port's): passes, none skipped.
  - **`ac_save_views`,** each case worked by hand in the console's bytes:
    - **One field of each kind:** a `u16`, a `u32`, an `s16`, a `u64` (`ftr_switch`), an `f32` (a tug-of-war area), a year in an `lbRTC_time_c`, a `char` name and a hole, converted both ways.
    - **Each container kind of bit-field:** `mQst_base_c`'s 16 bits; `mQst_errand_c`'s signed `pockets_idx` at -1 and `errand_type` at 2; `shop_info`'s `paint_color`, which crosses a byte; and the mushroom time's mixed containers.
    - **Each union rule:**
      - an errand under CHAIN, FIRST_JOB and NONE, with NONE's converted as the chain arm;
      - a special event under SHOP and DESIGNER, and none;
      - a town villager's memory as land and the islander's as island;
      - the contest letter's `u16`.
    - **The event areas:** a FOOT_RACE area, a place area (id 119) and a set-npc area (id 15) both ways; a pair no table names, as `int[11]`; a free area as its bytes.
    - **The dates:** an event area's `start_date` of December 25, set as `.month = 12, .day = 25`, converts to the console's `0C 19` and back. `renew_time` converts its year as a `u16` and its month and day as bytes.
    - **The others' header:** a protect code of 0x3C1C and three more words reads natively on the host, and the comment, banner and icon bytes are the console's both ways.
    - **The keep regions' padding:** a keep_mail region whose bytes from 0xBAA4 to 0xBAC0 are 0xA5 keeps them both ways, and its checksum is valid both ways.
    - **Checksums,** for each region kind: a valid console region reads valid on the host; one with a word off by one reads off by the same; an erased town region keeps its non-zero sum; the host's valid region writes a valid console one.
    - **Round trips:** random console bytes of each file kind, 64 seeds each, to the host and back, are their bytes again, union and checksum fields included.
    - **Through the adapter,** extending `card_port_test.c` with the views on a memory store:
      - a town file written through `CARDWrite` from a host `Save_t` whose version is 6 holds `00 00 00 06` at 0x26000 and `GAFE` at 0x26004;
      - a 0x200-byte read at 0x26000 gives the host's version;
      - a passport and a gift letter file the same at their offsets.
    - **Timing:** one whole-town conversion each way, and the 57 sectors' reads and writes through the adapter, printed and recorded in NOTES.
  - **`ac_import_disc`:** 41 `CResTIMG` headers converted, with `title.bti`'s image data offset read natively. Its texels are the disc's bytes.
  - **The package's version:** a package made at version 2 is refused with the message to import again.
  - **`ac_port_window`:**
    - A run with `--user-dir` and no settings file puts `card-a` in slot A. The window line reads `cards card-a -`, and `<user-dir>`'s saves directory holds `card-a.slsave`, the card's header save.
    - With `--set kit.card.slot_b=card-b`, the line reads `cards card-a card-b` and the saves directory holds `card-b.slsave`.
    - If either run writes a settings file, it holds no `kit.card` line, since the defaults were never changed and an override is never saved.
  - **Gates:** dev `check-tests`; ci-clang with 0 warnings; clang-format. The port's `ctest` with the disc, Dolphin and lavapipe, none skipped: the goldens unchanged, `ac_save_schema_check`, `ac_save_views` and `ac_port_window` among them.
- **Docs:**
  - **platform.md,** Saves: the card slots as settings, and pulling a card at a change. The paragraph on views gains a sentence: a port proves its schemas' coverage with `sonar_add_schema_check`.
  - **porting-model.md,** Data: the schema check. The sentence "schemas made from DWARF wait for a game with DWARF to read" becomes: the port's own build has DWARF for every type its game saves, so a schema written from the headers is checked against it, by `sonar_add_schema_check`. Making schemas from DWARF stays undone.
  - **decisions.md:** D46, accepted: schemas are written by hand from the game's headers and checked against the port's DWARF, rather than generated from it. The rationale is that unions, per-position arms and the dates are choices no DWARF holds, and a hand-written schema says them where they are reviewed. The alternative was a generator with a rules file, which spreads one structure's layout over two places.
  - **roadmap.md:**
    - row 11c done. Its work column says "a card in each slot by setting" for "cards in both slots". Its proof column loses "a town saved in `--window` loads after a restart", which row 9f's proof column gains;
    - "Steps 2a to 7h, 9a, 9b and 11a to 11c are specified", and "Steps 9c to 9f, 10 and 11d are specified the same way".
  - **port/README.md,** a new section, Saves: where cards live, the two slots and how to change them, and what is not saved yet (Famicom, Game Boy Advance).
  - **port/NOTES.md,** a new section, Saves: the file maps, the protect code, the keep regions' padding, the unions and their rules, the event-area table and each area's other casts, the checksums, the dates, the overrun, the files no view covers, and the timing. "What runs silent or does nothing" loses its Saves line.

#### Step 11d: moving saves between the port and Dolphin

- **Does:** lets a player move saves between a port's cards and Dolphin's, for any port on `kits/card`:
  - **`sl-card`** (`tools/card`), a command line over a port's save store. It lists cards and their files. It makes a card from a Dolphin card image or GCI folder, and adds GCI, GCS and SAV files, GCI folders and card images to a card. It exports a card as an image and extracts its files as GCIs into a folder, replacing the ones Dolphin would load.
  - **A store API in `kits/card`** (`sonar/card/store.h`). It reads and changes a store's cards while no slot holds them, with the checks the kit makes at insert, for `sl-card` and a later save manager.
  - **`formats/card`:**
    - GCS and SAV files read;
    - GCI names as Dolphin's GCI folder writes them;
    - a file added at the directory slot the caller names.
  - **Host copies aligned at 32 bytes.** `kits/card` starts each covered file's host copy on a 32-byte boundary, as the card library's buffers were, so a view converts a game's structures in place.
  - **Animal Crossing's views** convert each structure in place in the kit's host copy, without the static buffer they convert through today, and a new town file's 0xFF bytes convert without the warning they log today.
- **Why:**
  - A player who played in Dolphin brings a town into the port, and takes it back. Each card file is already in the store in the GCI layout, in the console's bytes also when a view gives the game the host's layout (memcard.h:61-62, step 11b), so moving one is copying its bytes. Nothing yet reads or writes a store's cards outside a running port.
  - platform.md promises a command-line tool that imports from and exports to the original formats.
  - Dolphin keeps a card one of two ways, as an image (`.raw`) or as a GCI folder. Its card manager exports GCI, GCS and SAV files, and reads all three.
  - `formats/card`'s comment says `sl_card_gci_file_name` gives Dolphin's name, but it replaces bytes with `_` where Dolphin escapes them. The two differ for a name with `/`, `:`, `__` or a control byte.
  - **The host copy's alignment.** The kit's host copy is a `sonar::Vector<uint8_t>` (memcard.cpp:39), allocated at `alignof(uint8_t)` through `sl_mem_alloc` (memory.hpp:22-25), which the system allocator serves at malloc's 16 bytes. The game's saved types are `ATTRIBUTE_ALIGN(32)`, so the port's ac_saves.c converts each structure in a static union and copies it to or from the host copy (ac_saves.c:19-28, 249-363; port NOTES.md, Saves). Every region of its file maps starts on a multiple of 32 (0x1440, 0x1460, 0xCF20, 0x19BC0, 0x26000, 0x4C000 and 0x3040, ac_saves.c:209-223), and each generated converter zeroes its structure before it fills it (the `memset` that opens each `_from_console` in ac_saves.schema.c), so converting in place in an aligned copy gives the bytes the union gives.
  - **The new file's warning.** A new file's blocks are 0xFF (memcard.h:205-206), and the game's first write to a new town file converts the whole file first (memcard.h:66-67). Each of its two `Save_t` regions then shows all five event areas in use, each of type 255 and id 255, so ac_saves.c logs "event save area (255, 255): no layout is known" once a run (ac_saves.c:124-133; NOTES.md, Saves, the event areas). No area of the game's has that pair: `mEv_reserve_save_area` stores the type it is given (m_event.c:2267-2301), and every type the game passes is an `event_table` value below `mEv_EVENT_NUM` (119, m_event.h:407).
- **Found by a prototype** (Dolphin built from upstream's tag 2609, its card code linked from that build's objects; formats/card as on master):
  - **Dolphin's checks.** `GCMemcard::Open` finds no validity issue in `formats/card`'s images, one with files fragmented by removes included. It reads each file's blocks equal to those written.
  - **Dolphin's images.** `formats/card` reads an image Dolphin made by create, import, remove and import. Each file it reads, entry and blocks, is byte for byte Dolphin's `ExportFile` of that slot.
  - **Importing a file:**
    - Dolphin's `ImportFile` raises the entry's copy counter by one. It sets the first block where it allocates, from the block after the last one allocated, and keeps the blocks.
    - `sl_card_image_add_file` keeps the copy counter and sets only the first block.
  - **Reading save files.** Dolphin's `ReadSavefile` reads `formats/card`'s GCIs, those with a first block of 0 included. It tells GCI, GCS and SAV apart by their size modulo 8192 (64, 0x150 and 0xC0):
    - **GCS:** the magic `GCSAVE`, and the entry at 0x110, whose block count the file's size gives.
    - **SAV:** the magic `DATELGC_SAVE`, and the entry at 0x80, with the bytes of each pair at 0x06, 0x2C, 0x2E, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3A, 0x3C and 0x3E swapped.
  - **The checker's link.** Dolphin's card code links on its own from the build's `GCMemcard.cpp.o`, `GCMemcardUtils.cpp.o` and `libcommon.a`, and the fmt its build found, with no missing symbols.
- **Read in Dolphin's source** (tag 2609):
  - **GCI names:**
    - A GCI folder names a new file with `GenerateDefaultGCIFilename` (GCMemcardDirectory.cpp). It decodes the maker code, game code and name from CP1252, or from Shift JIS on a Shift JIS card, cuts each at its first NUL, joins them as `<maker>-<game>-<name>.gci`, and applies `EscapeFileName`.
    - `GenerateFilename` (GCMemcardUtils.cpp) names the files of a card image Dolphin moves into a new folder, and the card manager's exports. It does the same with the bytes undecoded, and ".gci" added after the escape. Both give the same name to an ASCII name on an ANSI card. On a Shift JIS card they differ also for `\` (0x5C) and `~` (0x7E), which `GenerateDefaultGCIFilename` decodes as `¥` and `‾` on Linux and macOS (iconv's `SJIS`, StringUtil.cpp) and keeps on Windows (code page 932).
    - **`EscapeFileName`** (NandPaths.cpp):
      - a name of only dots becomes `__2e__` for each dot;
      - each `__` becomes `__5f____5f__`, taken left to right;
      - then each `"`, `*`, `/`, `:`, `<`, `>`, `?`, `\`, `|`, 0x7F and byte up to 0x1F becomes `__xx__`, in lowercase hexadecimal.
  - **GCI folders:**
    - A folder loads its files, ".gci" in any case and not its subfolders, in byte order of their paths.
    - It skips a file whose game code, maker code and name equal a file already loaded, so the first by name wins.
    - It reads the card's header from `MC_SYSTEM_AREA` when that file exists, but writes it only in a build with `_WRITE_MC_HEADER`, which is off.
    - Without one, the card is 128 Mbit (2,043 blocks), unless Dolphin's card size setting is 4 to 64 Mbit. It is Shift JIS in an NTSC-J game.
  - **Where Dolphin keeps a card.** Slot A is a GCI folder unless the player picks an image (`MemoryCardFolder`, MainSettings.cpp).
    - The folder is `<user>/GC/<USA|EUR|JAP>/Card A`.
    - An image is `<user>/GC/MemoryCardA.<region>.raw`, with `.<blocks>` before `.raw` for a card smaller than 2,043 blocks.
    - `<user>` (UICommon.cpp):
      - Linux: `~/.local/share/dolphin-emu`, or `~/.dolphin-emu` when that exists;
      - macOS: `~/Library/Application Support/Dolphin`;
      - Windows: `%APPDATA%\Dolphin Emulator`, or `Documents\Dolphin Emulator` when that exists;
      - `DOLPHIN_EMU_USERPATH`, or `User` beside a portable build, on each of them.
  - **Rebinding.**
    - `ImportFile` rebinds two games' files to the card's serial: F-Zero GX's `f_zero.dat` of 4 blocks, and Phantasy Star Online's `PSO_SYSTEM` and `PSO3_SYSTEM` (`FZEROGX_MakeSaveGameValid` and `PSO_MakeSaveGameValid`).
    - A GCI folder rebinds the same files when they are copy-protected.
- **Settled here:**
  - **`formats/card`** (`format.h`):
    - **GCI names.** The signature becomes `sl_card_gci_file_name(const sl_card_dir_entry* entry, uint16_t encoding, char* buffer, size_t capacity, size_t* length)`, giving `GenerateDefaultGCIFilename`'s name in UTF-8.
      - On an ANSI card (0), CP1252 is decoded to UTF-8. The five bytes CP1252 leaves undefined (0x81, 0x8D, 0x8F, 0x90, 0x9D) are escaped `__xx__`, where Dolphin on Linux and macOS drops them. A name never loses a byte.
      - Two files can take one name, as in Dolphin: a code or name cut at a NUL leaves out the bytes after it, and a dash can move between the codes and the name (game `CD-E` with name `x`, and game `CD` cut at a NUL with name `E-x`, both give `<maker>-CD-E-x.gci`). `extract` refuses the second in a run (below).
      - On a Shift JIS card (1), every byte from 0x80 is escaped `__xx__`, where Dolphin decodes it. `\` and `~` stay ASCII, so `\` is escaped as on an ANSI card, where Dolphin on Linux and macOS gives `¥` and `‾`. A Shift JIS table is not worth its size for a name, which only matters for a file no folder has yet (`extract`, below).
      - `SL_CARD_GCI_NAME_MAX` (235) is the longest name, its NUL included: 38 bytes of codes and name at 6 each, two dashes and ".gci". Too small a buffer is `SL_CARD_INVALID_ARGUMENT`, with the length still given, as today.
    - **Save files.** `sl_card_savefile_read(const void* data, size_t size, sl_card_dir_entry* entry, size_t* blocks_offset)` reads a GCI, GCS or SAV file as `ReadSavefile` does, by its size modulo 8192 and its magic. It gives the entry, with a GCS's block count from its size and a SAV's swapped pairs swapped back, and where the blocks start. Any other size is `SL_CARD_BAD_FILE`, a wrong magic `SL_CARD_BAD_HEADER`, a GCI or SAV whose size is not its block count's `SL_CARD_TRUNCATED`. The code is adapted from Dolphin's GCMemcardUtils.cpp, with its GPL-2.0-or-later notice.
    - **A file at a slot.** `sl_card_image_add_file_at(void* data, size_t size, const sl_card_dir_entry* entry, const void* blocks, uint32_t slot)` adds a file as `sl_card_image_add_file` does, at the slot given, which must be free (`SL_CARD_EXISTS` otherwise). `sl_card_image_add_file` becomes it at the first free slot.
  - **Host copies** (`memcard.h`):

    ```c
    /* A view's host copy starts on a multiple of this, as the card library's buffers did. */
    #define SL_MEMCARD_HOST_ALIGN 32u
    ```

    - The view's contract gains a line: `host` starts on a multiple of `SL_MEMCARD_HOST_ALIGN`, so a view may convert a structure of that alignment in place.
    - The kit allocates each host copy through `sl_mem_alloc` at that alignment, zeroed as today, and frees it as today. Nothing else about the copy changes.
  - **The port's views** (`port/adapter/ac_saves.c`):
    - Each region's structure converts from the console's bytes straight into the host copy at its offset, and back from there. The static `bounce` union goes.
    - `_Static_assert`s check that each converted type's alignment is at most `SL_MEMCARD_HOST_ALIGN`, and that each region's offset is a multiple of its type's alignment.
    - `log_unknown` logs no area of type 255 and id 255. Such an area still converts as `int[11]`, as any pair no layout names, so its bytes round-trip as before. Any other pair no layout names is logged once a run, as today.
  - **The store API** (`kits/card/include/sonar/card/store.h`):

    ```c
    #define SL_MEMCARD_STORE_REPLACE 0x1u /* the card, or the file of the same game, maker and name, is replaced */

    SL_API int sl_memcard_store_valid_name(const char* card);
    SL_API void sl_memcard_store_new_serial(const char* card, uint64_t format_time, uint8_t serial[32]);
    SL_API int32_t sl_memcard_store_cards(sl_save_store store, int (*fn)(void* user, const char* card), void* user);
    SL_API int32_t sl_memcard_store_info(sl_save_store store, const char* card, sl_card_image_info* out);
    SL_API int32_t sl_memcard_store_files(sl_save_store store, const char* card,
                                          int (*fn)(void* user, uint32_t file_no, const sl_card_dir_entry* entry,
                                                    const void* gci, size_t size),
                                          void* user);
    SL_API int32_t sl_memcard_store_create(sl_save_store store, const char* card, const sl_card_format_desc* format,
                                           uint32_t flags);
    SL_API int32_t sl_memcard_store_import_image(sl_save_store store, const char* card, const void* image,
                                                 size_t size, uint32_t flags);
    SL_API int32_t sl_memcard_store_import_gcis(sl_save_store store, const char* card, const sl_card_format_desc* format,
                                                const void* const* gcis, const size_t* sizes, uint32_t count,
                                                uint32_t flags);
    SL_API int32_t sl_memcard_store_export_image(sl_save_store store, const char* card, void* buffer,
                                                 size_t capacity, size_t* size);
    SL_API int32_t sl_memcard_store_add_gci(sl_save_store store, const char* card, const void* gci, size_t size,
                                            uint32_t flags, uint32_t* file_no);
    SL_API int32_t sl_memcard_store_get_gci(sl_save_store store, const char* card, uint32_t file_no, void* buffer,
                                            size_t capacity, size_t* size);
    SL_API int32_t sl_memcard_store_remove_file(sl_save_store store, const char* card, uint32_t file_no);
    SL_API int32_t sl_memcard_store_remove(sl_save_store store, const char* card);
    SL_API const char* sl_memcard_result_string(int32_t result);
    ```

    - **What a card is.** A card is what `sl_memcard_insert` would show: the header save and the file saves memcard.h names.
      - A file save that is damaged or not a GCI, past slot 126, a second file of one name, or past the card's space is left out and left in the store, logged as at insert.
      - Files are given in slot order, and `sl_memcard_store_files` gives each file's GCI bytes, valid during the call.
      - `sl_memcard_store_cards` lists the saves that hold a `card.header` section, in byte order.
    - **Results** are the card library's codes, as the kit's are:
      - `SL_MEMCARD_NO_CARD`: no such card;
      - `SL_MEMCARD_NO_FILE`: no file at the slot;
      - `SL_MEMCARD_EXIST`: the card exists, or a file of the same game, maker and name, without `SL_MEMCARD_STORE_REPLACE`;
      - `SL_MEMCARD_NO_ENTRY` and `SL_MEMCARD_INSUFFICIENT_SPACE`: the card is full;
      - `SL_MEMCARD_BROKEN`: a damaged header save, image or GCI, with `sl_card_result_string`'s reason logged;
      - `SL_MEMCARD_IO_ERROR`: the store failed;
      - `SL_MEMCARD_BUSY`: a slot of this process holds the card through the same store (the same `sl_save_store` id), put in by `sl_memcard_insert` or by its slot setting (memcard.h:142-168, step 11c), checked under the kit's lock (Threads, below);
      - `SL_MEMCARD_FATAL_ERROR`: a bad argument.

      Changing a card while another process holds it is the player's to avoid, and the docs say so. No lock reaches across processes: the save store serializes calls on one store with a mutex of its own (fs.h:319-320, save_store.hpp:107), and nothing in sonarlib locks a file. A port that binds the slot settings holds its slot A card for the whole run (`card-a` by default in Animal Crossing's `--window`, roadmap.md 11c, Proof), and a game's save is many writes, each its own save (memcard.h:15-17), so a card read while the game saves can hold half of one. A lock across processes is left out (below).
    - **Card names** are memcard.h's: 1 to `SL_MEMCARD_CARD_NAME_MAX` (59) characters of a-z, 0-9, `_` and `-` (memcard.h:118-123), checked by `valid_card_name` (memcard.cpp:98), which refuses a name ending in `-f` and three digits, since it would read as another card's file save (step 11c). The API gives `SL_MEMCARD_FATAL_ERROR` for a name it refuses. `sl_memcard_store_valid_name` is that check, 1 for a name the kit and the API take and 0 otherwise, so a tool can refuse a name before it makes anything.
    - **Checks first.** Each call checks everything before its first write: the image or GCI, the names, the space, the slots. Each write is one save, written atomically. A store failure part way through returns `SL_MEMCARD_IO_ERROR` and leaves every save whole:
      - creating or importing writes the header save first, then the files;
      - replacing writes the new saves over the old ones, which keeps the store's backups, then removes every other file save of the card, shown or not, as formatting does;
      - removing removes the files first, then the header save.
    - **Creating** writes a header from the format (`sl_card_format_desc`: size, encoding, device ID, serial). It first removes file saves that a cut-short remove left under the name, so a new card holds no files. A size of 0 is the kit's 16 Mbit. Any other size than 4, 8, 16, 32, 64 or 128 Mbit, or an encoding other than 0 (ANSI) or 1 (Shift JIS), is `SL_MEMCARD_FATAL_ERROR`.
    - **Serials.** `sl_memcard_store_new_serial` is the kit's serial for a newly formatted card: the name's FNV-1a hash where a card keeps its flash ID, then the format time in console ticks (`new_serial`, memcard.cpp:224-234). The kit uses it, with `sl_os_ticks`, wherever it formats: at the insert of a card the store lacks, a slot setting's included (`load_header`, memcard.cpp:307-315), and in `sl_memcard_format` (:883-907).
    - **Importing an image** makes the card from an image of 4 to 128 Mbit, its header and its files at their slots, each entry as the image has it. A damaged file in the image refuses the import (`SL_MEMCARD_BROKEN`).
    - **Importing GCIs** (`sl_memcard_store_import_gcis`) makes the card from a format, as creating does, and `count` GCI files, put at slots 0 up in the order given, each entry as its GCI has it.
      - A damaged GCI is `SL_MEMCARD_BROKEN`, two of one game, maker and name `SL_MEMCARD_EXIST`, more than 127 `SL_MEMCARD_NO_ENTRY`, and more blocks than the card's `SL_MEMCARD_INSUFFICIENT_SPACE`, each before any write.
      - With `SL_MEMCARD_STORE_REPLACE` it replaces a card of the name as importing an image does: its saves go over the old ones, so the old card's backups are kept.
      - `sl-card import` makes a card from a GCI folder with it. Creating and then adding each file would remove the old card's file saves, their backups with them, before the new ones were written.
    - **Exporting an image:**
      - `formats/card` formats an image with the card's header, then adds each file at its slot, in slot order, with `sl_card_image_add_file_at`.
      - Its size is the card's, which a NULL buffer asks for.
      - The export is deterministic: importing it and exporting again gives the same bytes. Each file's first block is where the export put it, and its copy counter is kept.
    - **Adding a GCI** puts it at the card's first free slot. With `SL_MEMCARD_STORE_REPLACE`, it goes over the file of the same game, maker and name, in that file's slot. Its entry is kept as the GCI has it, as at insert. A file a view covers needs nothing more: the kit makes its host copy from its console bytes at the game's first read or write (memcard.h:66-67).
    - **Threads:** any thread but interrupt context. Calls on one store are serialized by the store. A changing call holds the kit's lock from its check of the slots through its last write, as the kit holds it across its own writes (`run`, memcard.cpp:483-498; `deliver`, :638-653), so a slot change from a setting waits for it and then loads the whole card. Holding it for the check alone would let a setting applied between the check and the writes put in a card half written. The wait falls only on a process that runs the API and the kit together, the later overlay, not `sl-card`. The API needs a store and nothing else: not core os, not `sl_memcard_init`.
  - **`sl-card`:**

    ```
    sl-card (--app <name> [--org <name>] | --user-dir <dir> | --saves <dir>) <command>
      cards                                   the store's cards
      files <card>                            a card's files
      new <card> [--mbits <n>] [--encoding ansi|sjis]
      import <card> <image | folder> [--replace] [--mbits <n>] [--encoding ansi|sjis]
      add <card> <file | folder | image>... [--game <code>] [--replace]
      export <card> <image> [--replace]
      extract <card> <folder> [<slot>...] [--game <code>] [--replace]
      remove <card> [<slot>...]

    The store is a port's: --app and --org as the port names them, the port's --user-dir, or with
    --saves the store's directory. Quit the game first: a running port holds the cards its slots name.
    Exits 0 when done, 1 when refused or failed, 2 for a usage error.
    ```

    - **The store:**
      - `--app` is a port's own, as `sl_fs_desc` names it: the app, and the org, none unless given (`org_name` NULL, `sl_fs_desc`'s default, fs.h:57-60), since `sl-card` serves any port and takes its defaults from the library's. Each port's README gives its own; Animal Crossing's port is `--app animal-crossing` (port/adapter/main.c:312-313), named there and not in sl-card's usage or platform.md.
      - `--user-dir` is the port's `--user-dir`.
      - `--saves` is a store's directory itself.

      Exactly one is given, and the tool prints the store's host path. `new` and `import` check their input and the card's name (`sl_memcard_store_valid_name`) before they make a missing store directory, so a refused run leaves none. Every other command refuses a missing store.
    - **`cards`:** one line per card, giving its name, its blocks as the console counts them (59, 123, 251, 507, 1019 or 2043), its encoding, its files and its free blocks. A card that cannot be read gives its name and the reason on its line, and the listing goes on, exiting 0.
    - **`files`:** one line per file, giving:
      - its slot, game and maker codes, and blocks;
      - the time its entry was last written, as the console's clock read it, counting from 2000, with no time zone: the kit sets it from `sl_os_ticks` (`now_seconds`, memcard.cpp:88), which counts local time (os.h:367-369);
      - its name, with bytes outside printable ASCII as `\xNN`.

      When the entry names a comment, the comment's two strings follow on the next line, decoded as the name is.
    - **`new`:** a card of `--mbits` (default 16, the kit's) and `--encoding` (default `ansi`), with a new serial at the host's clock: its local time in console ticks through `sl_os_calendar_to_ticks`, which without a running os counts at the GameCube's rate (os.h:384-386, time.cpp:39-42), since `sl_os_ticks` is 0 before core os starts (cpu.cpp:939-942).
    - **`import`:** a card made from one of these:
      - an image, which keeps the image's header and slots;
      - a GCI folder, which gives a new card of `--mbits` (default 128, Dolphin's) and `--encoding` (default `sjis` when the folder has files and each one kept has a game code ending in `J`, Japan's; `ansi` otherwise, an empty folder's included). Its files are loaded as Dolphin loads the folder: ".gci" in any case, in byte order of their names. A file that cannot be read or is not a GCI, and a later file of the same game, maker and name, is named in a warning and left out, as Dolphin leaves it out. `MC_SYSTEM_AREA` is not read. The card is written with `sl_memcard_store_import_gcis`, the files in that order.

      `--mbits` and `--encoding` with an image are refused (exit 1): an image keeps its own size and encoding.

      The card may not exist unless `--replace` is given. A port that binds the slot settings writes the card its slot A setting names at its first run (memcard.cpp:307-315; `card-a.slsave` in roadmap.md 11c, Proof), so importing under that name needs `--replace`, or another name and the slot's setting. The port's README says so.
    - **`add`:** files added to a card that exists:
      - GCI, GCS and SAV files, by their size and magic;
      - a folder's GCI files, loaded as `import` loads a folder;
      - an image's files.

      `--game` keeps only one game code's files, four characters. Two inputs of one game, maker and name are refused. A file of the same game, maker and name as one on the card is refused unless `--replace` is given. Every file is read and checked, and the card's space with them, before the first is added.
    - **`export`:** the card's image, written atomically. A file already at the path is refused unless `--replace` is given.
    - **`extract`:** the card's files, all or the slots named, as GCIs in the folder, each written atomically.
      - A file goes over the first `.gci` file by name in the folder with its game, maker and name, which is the one Dolphin loads, whatever that file's name. Any others with the same game, maker and name are named in a warning.
      - With none, it gets `sl_card_gci_file_name`'s name. A file of that name with another game, maker or name is refused, and so is a name an earlier file of the run took, its ASCII letters compared in either case, as the file systems of Windows and macOS compare them.
      - Going over a file at all needs `--replace`.
      - Every target is chosen and checked before the first write.
      - The folder is created when missing, also when no file is extracted.
    - **`remove`:** the files named, or with no slot the card.
    - **Exit status** is 0 when done, 1 when refused or failed (stderr names the card, the file and the reason), and 2 for a usage error with the usage on stderr. An option given twice is a usage error. Nothing is changed by a run that exits 1 before its first write. One that fails part way says what it wrote.
  - **The Dolphin checker,** for the proof only:
    - `tests/dolphin/card_checker.cpp` is a program on Dolphin's own card code, built when `SONAR_DOLPHIN_BUILD` names a build tree of Dolphin's tag 2609.
    - The configure step reads the source tree and fmt from the build tree's `CMakeCache.txt` (`dolphin-emu_SOURCE_DIR`, and the fmt Dolphin's build found). It checks `Source/Core/Common/scmrev.h` for `SCM_DESC_STR "2609"`, and fails otherwise. It links `GCMemcard.cpp.o`, `GCMemcardUtils.cpp.o`, `libcommon.a` and fmt.
    - It is built in C++23 without `sl_target_defaults`, so sonarlib's warnings do not apply to Dolphin's headers, and it links nothing of sonarlib.
    - **Its commands:**
      - `check <image>`: `Open`'s validity issues and each slot's file name;
      - `make <image> <mbits> <gci | -slot>...`: `Create` with a fixed serial and time, then imports and removes, then `Save`;
      - `export <image> <folder>`: `ExportFile` of each slot, as `GenerateFilename` plus ".gci";
      - `convert <file> <gci | gcs | sav> <out>`: `ReadSavefile`, then `WriteSavefile`.
  - **The tier.** `dolphin`, a test tier that needs that build tree. The `dolphin` preset adds it to the dev preset's tiers, with `SONAR_DOLPHIN_BUILD` from the environment. Like every tier it never skips: with the tier on and no such build, configure fails.
  - **What stays as it is:**
    - the store's layout;
    - the kit's behavior, 11b's views and 11c's slot settings included, but for the serial's code moving into `sl_memcard_store_new_serial`, a slot change waiting on a changing call of the API, and the host copy's alignment;
    - `formats/card`'s other calls.
- **Files:**
  - **`formats/card`:** `include/sonar/card/format.h` and `src/format.cpp`; `tests/format_test.cpp` and `tests/format_c.c`.
  - **`kits/card`:**
    - `include/sonar/card/memcard.h`, for `SL_MEMCARD_HOST_ALIGN` and the view's contract;
    - `include/sonar/card/store.h` and `src/store.cpp`;
    - `src/card_store.hpp` and `src/card_store.cpp`, the store code the kit and the API share;
    - `src/memcard.cpp`, which uses them and aligns its host copies;
    - `tests/store_test.cpp`, `tests/store_c.c` and `CMakeLists.txt`.
  - **`tools/card`:** `main.cpp`, and `tools/CMakeLists.txt`.
  - **Tests:**
    - `tests/unit/tools/card_test.cpp`, which runs `sl-card`;
    - `tests/dolphin/card_checker.cpp`, `tests/dolphin/card_fixtures.cpp`, `tests/dolphin/card_dolphin.cmake` and `tests/dolphin/CMakeLists.txt`;
    - `tests/CMakeLists.txt`, `cmake/SonarTargets.cmake` (the tier) and `CMakePresets.json`;
    - the root `CMakeLists.txt`, whose `SONAR_BUILD_TOOLS` and `SONAR_TEST_TIERS` docstrings name `sl-card` and the tier.
  - **Docs:** `docs/platform.md`, `docs/validation.md`, `docs/reference-projects.md` and `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/ac_saves.c` and `port/tests/save_views_test.c`;
    - `port/CMakeLists.txt` builds `sl-card` with `ac_port`;
    - `port/README.md` covers moving a town;
    - `port/NOTES.md`.
- **Internal interfaces:**
  - **`card_store.hpp`** holds the store code memcard.cpp's store section and the helpers above it have today, taking a store and a card name in place of a `Slot`:
    - the save names (`file_save_name`, memcard.cpp:116), the card name check (`valid_card_name`, :98), `valid_mbits` and `data_blocks`;
    - writing and reading the header save and a file save, the latter with its time as the save's (`write_header`, `write_file`, :168-200);
    - listing a card's file slots (`list_file_saves`, :236-270);
    - the checks at load (`load_file`, :272-304), giving each file's entry and GCI bytes;
    - the serial (`new_serial`, :223-234).

    It holds no views and no slots. A missing header save is "no such card" there.
  - memcard.cpp keeps its slots, its settings and its views, and calls it. It sets each loaded file's view (today in `load_file`, :299), and formats a card the store lacks at insert (today in `load_header`, :307-315).
  - The kit's slots are reached by `store.cpp` through two internal calls: `std::unique_lock<std::mutex> memcard_lock()`, the kit's lock, and `bool memcard_holds(sl_save_store, const char* card)`, called with it held: true when a slot is inserted with that name and the kit's store is that store.
- **Behavior kept:**
  - Every port on the kit sees the same cards, results and store bytes.
  - `kit_card` and `fmt_card` pass unchanged, 11b's view cases and 11c's slot setting cases among them, but for `sl_card_gci_file_name`'s cases, which take the encoding and Dolphin's escapes.
  - The port's runs and goldens are unchanged, and `ac_save_views`' cases pass unchanged, its buffers aligned at 32 as today (save_views_test.c:42-44).
- **Leaves out:**
  - **Rebinding** a save tied to a card's serial: Phantasy Star Online's and F-Zero GX's, which Dolphin rebinds. `sl-card` moves such a file unchanged. A port of one of those games brings its rule, as platform.md says. Animal Crossing ties none of its files to a card: the copy-protect numbers in its town and passport files are random at each save (`mCD_get_land_copyProtect` and `mCD_SetCopyProtect`, `m_card.c:3310` and `:4632`), not the card's serial, and the game never reads the card's serial, format time or first block. Its tie is the no-move and no-copy permission in the directory entry, which `sl-card` keeps.
  - The overlay's import and export: core's ui cannot depend on `kits/card`. It needs a hook in the save store for formats, later. The overlay's Saves page, which 11c leaves for this API, comes with them (roadmap.md 11c, Leaves out).
  - **A lock across processes.** A card that a running port's slot holds is changed by `sl-card` only if the player ignores the docs' rule to quit the game first. A lock file per card, held while a slot holds it, or a lock over the whole store in core fs, would refuse it; both change the kit or core, which this step does not.
  - **Dropping a file on the game window.** platform.md promises it; it comes with the overlay's.
  - **Writing GCS and SAV files.** Dolphin and every save tool read GCI.
  - **`MC_SYSTEM_AREA`,** which Dolphin does not write.
  - **Whole images byte for byte equal to one made elsewhere,** whose directory counters and block places are their maker's. Files are byte for byte equal, and Dolphin accepts the image.
  - Wii and Switch saves.
- **Proof:**
  - **`fmt_card`,** new cases, against bytes worked by hand:
    - `sl_card_gci_file_name`:
      - a plain ASCII name;
      - two files that take one name, one by a NUL in its game code and one by a dash;
      - a name with `/`, `:`, `"`, `\`, `|`, `?`, `*`, `<`, `>`, 0x7F and 0x01;
      - `__`, `___` and `____`;
      - a name of 32 bytes with no NUL, and one cut at a NUL with bytes after it;
      - codes cut at a NUL;
      - CP1252's 0xE9 and 0x80 decoded to UTF-8, and 0x81 escaped;
      - the same bytes on a Shift JIS card, escaped;
      - the longest name at exactly `SL_CARD_GCI_NAME_MAX`, and a buffer one byte short.
    - `sl_card_savefile_read` on a GCI, a GCS whose stored block count is 1, and a SAV, each made by hand from one entry and blocks: the same entry and blocks. Also refused: a GCS with a wrong magic, a SAV one block short, and a size of 8192 + 100.
    - `sl_card_image_add_file_at`: at slots 5 and 2 of an empty card, in that order. Each lands at its slot, with blocks allocated as `add_file`'s. A taken slot gives `SL_CARD_EXISTS`, and slot 127 `SL_CARD_INVALID_ARGUMENT`.
  - **`kit_card`,** a new case in `memcard_test.cpp`, "a view's host copy is aligned": a view whose `to_host` and `to_console` record `host`'s address modulo `SL_MEMCARD_HOST_ALIGN`, over five covered files of 1 to 5 blocks, each read, written and given an entry change that keeps it in its view. Every call sees 0.
  - **`kit_card`,** new cases for `store.h` in `store_test.cpp` and `store_c.c`, added to `kit_card`'s sources (kits/card/CMakeLists.txt:11), on a file store below the build directory:
    - create, info and files:
      - a new card's header;
      - a cut-short remove's file saves removed by create;
      - a name ending `-f001` refused, and an encoding of 2.
    - `sl_memcard_store_valid_name`: 1 for `card-a` and a name of 59 characters; 0 for `Card A`, `card-f001`, an empty name and one of 60 characters.
    - import and export:
      - an image made by `formats/card` with files at slots 0, 3 and 7, fragmented by a remove, imports with its slots and entries;
      - its export, imported and exported again, is the same bytes;
      - the export's files read equal to the image's.
    - import GCIs:
      - three GCIs land at slots 0, 1 and 2 with their entries and bytes;
      - a duplicate, a damaged GCI, 128 GCIs and more blocks than the card's are each refused before any write;
      - with `SL_MEMCARD_STORE_REPLACE` over a card of five files, the card holds the three, the backups of the old file saves at slots 0 to 2 are kept, and the old file saves at 3 and 4 are gone.
    - add and get: a GCI added at the first free slot, and read back byte for byte. One of the same name is refused without `SL_MEMCARD_STORE_REPLACE`, and goes into the first's slot with it. A GCI too large for the space, and the 128th file, are refused before any write.
    - **What insert would show.** The damaged, duplicate, oversized and past-slot-126 file saves that memcard_test's "a damaged header save breaks the card until it is formatted; damaged file saves are skipped" puts in the store (memcard_test.cpp:676) are left out of files and export, and logged. After the store API writes a card, the kit's insert shows the same files, entries and bytes.
    - **Busy.** A card in slot 0, put in by `sl_memcard_insert` and again by its slot setting, gives `SL_MEMCARD_BUSY` to every changing call, through the same store, and none through another store id. After eject, and after the setting is emptied and the change delivered, it works.
    - **Order of writes.** On a file store where one save cannot be written (a directory where the third file save's temporary file goes), an import fails at that file with `SL_MEMCARD_IO_ERROR`. Every save left is whole, and the kit's insert shows the header and the files before it. A replace keeps the old files' backups. A closed store refuses every call before any write.
    - `store_c.c` calls every function from C.
  - **`tools_card`,** `sl-card` run on directories below the build directory:
    - every command's output for a card made through `store.h`;
    - `--saves` and `--user-dir` reaching the same store;
    - `--app` with `XDG_DATA_HOME` set below the build directory;
    - each refusal's message and exit status 1, the card unchanged:
      - `import` onto a card that exists;
      - `add` to a missing card;
      - `add` of a duplicate without `--replace`;
      - `export` over a file;
      - `extract` over a file;
      - `extract` onto a name taken by another file;
      - `extract` of two files that take one name, neither written;
      - `add` of two inputs of one game, maker and name;
      - `import` of an image with `--mbits`;
      - `new` with a refused card name, and `import` of a damaged image, on a missing store: no directory made;
    - a folder `import` with `--replace` over a card: the card holds the folder's files, and the store keeps the old file saves' backups;
    - a folder with a file that is not a GCI and a duplicate: each named in a warning and left out;
    - `cards` with a card whose header save is damaged: its name and the reason, status 0;
    - usage errors with status 2: no store, two stores, an unknown command, a bad `--mbits`, a `--game` that is not four characters, an option given twice.
  - **`card_dolphin`,** in the `dolphin` tier: a CMake script that runs `card_fixtures` (`formats/card` and `kits/card`, writing the inputs), `sl-card` and `card_checker`, and compares their files byte for byte:
    1. **Dolphin's own files.** `card_fixtures` writes GCIs of 1, 3 and 9 blocks. Their names have `/`, `:`, `__` and 0x01, and none is a file Dolphin rebinds. Their comments, icons and permissions vary. `card_checker convert` gives the GCS and SAV of one.
    2. **Dolphin's image.** `card_checker make` builds a 16 Mbit image: import the three, remove the first, import it again. That fragments the card and raises the copy counters.
    3. **Image in.** `sl-card import` of that image, then `extract`, equals `card_checker export` of it: the same names and the same bytes.
    4. **Image out.** `sl-card export` of the card:
       - `card_checker check` finds no issue and the same file names;
       - `card_checker export` of it equals the files extracted, but for each entry's first block.
    5. **Deterministic export.** The export imported to a second card and exported again is byte for byte the first export.
    6. **A GCI folder.** The folder `card_checker export` wrote, imported with `sl-card import` and extracted into an empty folder, gives the same file names and bytes. Extracting again over the first folder with `--replace` leaves it byte for byte as it was.
    7. **GCS and SAV.** `sl-card add` of the GCS and the SAV to empty cards, then `extract`, gives each the GCI that `card_checker convert` makes of it.
    8. **The game's own writes.** `card_fixtures` runs `kits/card` on a file store with core os:
       - it creates a file, writes it in parts, sets its graphics and comment, and renames it;
       - it formats a second card and makes three files there, deleting the middle one.

       `sl-card export` of each card passes `card_checker check`. `card_checker export` equals `sl-card extract`, but for first blocks.
  - **`ac_save_views`,** a new case, "a new file": a town file of 0x72000 bytes of 0xFF converts to the host and back to the same bytes, and logs nothing on `saves`. The case of a pair no table names still logs it once.
  - **Gates:**
    - dev `check-tests`;
    - the `dolphin` preset's `ctest` with `SONAR_DOLPHIN_BUILD` set to the tag 2609 build, none skipped;
    - ci-clang with 0 warnings, and clang-format;
    - the port's `ctest` against the new library, on 11c's port half, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged;
    - `sl-card` from the port's build moving a town to and from Dolphin's default card folder, run by hand on a copy of it below the build directory: imported over the `card-a` that 11c's `--window` writes, with `--replace`, and extracted back.
- **Docs:**
  - **platform.md,** Original formats:
    - the table's GCI row adds GCS and SAV files, which `formats/card` reads;
    - the sentence on the save manager and a command-line tool says `sl-card` imports and exports today and the overlay later;
    - the paragraph on rebinding says `sl-card` moves those files unchanged until a port brings its game's rule.

    A short section, "Moving saves", gives `sl-card`'s commands, the two Dolphin layouts, and the rule to quit the game first, since a running port holds the cards its slots name and nothing locks them across processes. It names no port; each port's README gives its `--app` and `--org`.
  - **format.h:** the comment on names, which says two files can take one name, and on the two calls added.
  - **validation.md:**
    - the tiers table gains `dolphin`;
    - a paragraph on the card checker: Dolphin's own card code, linked from the player's Dolphin build, checks sonarlib's images and files.
  - **reference-projects.md:** Dolphin's row names the GCS and SAV reading adapted, and the checker.
  - **memcard.h:** the view's contract on `host`'s alignment.
  - **roadmap.md:**
    - row 11d done, its proof reading "a Dolphin card image and GCI folder imported and their files extracted byte for byte; images exported from the port valid in Dolphin with the same files; an export of an export the same bytes";
    - "Steps 2a to 7h, 9a, 9b and 11a to 11d are specified", and "Steps 9c to 9f and 10 are specified the same way", after 11c's wording (roadmap.md 11c, Docs);
    - in "Steps 11a to 11d", the lines of 11b, 11c and 11d end "specified in full in [Step 11b]…[Step 11d] below", as 11a's does, and the sentence "Steps 11c and 11d are specified here, each in a document change of its own, before they start; until then their rows in M6's table say only what they must prove" goes.
  - **The port's README,** in the Saves section 11c adds: moving a town from Dolphin and back:
    - `sl-card`'s path in the build, and the port's `--app animal-crossing` and `--org sonarlib`;
    - the card names: `card-a`, which the first `--window` run writes, so an import over it takes `--replace`, or another name set as `kit.card.slot_a`;
    - Dolphin's default card image and folder on each platform;
    - the commands, and quitting both programs first.
  - **The port's NOTES.md,** Saves: the host copy is aligned at 32, so each structure converts in place and no static buffer is used; a new town file's areas of type 255 and id 255 are not logged.

#### Step 9f0: the port's known faults

- **Does:** fixes six faults in the Animal Crossing port. 9f's survey found them, and a new game shows them in its first minutes. All are the port's, in its edits and its importer; sonarlib does not change.
  1. **jaudio's DVD queue** holds 0x80 messages of the host's size.
  2. **Two display lists that end in the next list.** On the console they ran on into the list after them in memory. They now branch to that list.
  3. **The field's part ids** stay below 2^24 for the blocks outside the town.
  4. **`forest_1st.arc`'s nine other message tables** (mail, maila, mailb, mailc, ps, psz, select, super and superz) are converted as `string_data_table.bin` is.
  5. **`forest_2nd.arc`'s `fgnpcdata.bin`** is converted as `fgdata.bin` is.
  6. **`forest_2nd.arc`'s house walls and floors:** each record's palette is converted, and its texels are kept.

  The importer's version goes from 3 to 4, so a package made before this step is refused, and the player imports the disc again.
- **Why:**
  - **The DVD queue.**
    - `jaudio_NES`'s DVD thread declares its queue's buffer as `s32 msgbuf[0x80]` and passes it to `OSInitMessageQueue` cast as `OSMessage*`, with `ARRAY_COUNT(msgbuf)` messages (`dvdthread.c:26`, `140`). An `OSMessage` is a pointer (`OSMessage.h:16`), so on the host the queue's 0x80 messages take 0x400 bytes, twice the buffer.
    - Core os keeps the messages in the array it was given (kits/dolphin_os, `sl_dolphin_os_queue_init`). So messages 64 to 127 land on what 11d's build places after the buffer: the queue's own fields, `audio_root_path`, and jaudio's statics, among them its callbacks `NA_DACOUT_CALLBACK` to `NA_VFRAME_CALLBACK` at slots 120 to 124.
    - The thread sends each task as a pointer to its slot in `CALLSTACK` (`dvdthread.c:114-134`). `CreateAudioTask` calls `NA_VFRAME_CALLBACK` when it is not NULL (`sub_sys.c:675-677`). Once the ring has passed slot 124 it calls a slot of `CALLSTACK`, and the program dies with its PC there.
    - Left idle at the title, the port dies this way between ticks 5737 and 5751. With the prototype's replay of a new game (below), it dies at tick 557.
    - Every other queue the game makes has a buffer of `OSMessage` or `OSMesg`: JKernel's, JUTVideo's, JUTException's, the irq and pad managers', `initial_menu.c`'s, and jaudio's neos, audio, heap control, emusound and `AG` queues.
  - **The lists.**
    - `ledit_common_mode` (`rst_win.c:247`) sets the name keyboard's modes and has no `gsSPEndDisplayList`. On the console `rst_win_mode` follows it in memory (0x476030 + 0x28 = 0x476058, the decomp's `symbols.txt`), and that list loads the keyboard's TLUT and texture, then ends. `m_ledit_ovl.c:191` calls `ledit_common_mode` alone, so the keyboard drew with `rst_win_mode`'s texture.
    - The host's linker puts `rst_win_v` after it. The kit reads vertices as commands and refuses the keyboard's tasks, 614 in the replay below, and the keyboard draws black.
    - `gba_win_mb_before_model` (`gba_win.c:112`, called by `m_gba_ovl.c:236`) is the same: three commands, followed on the console by `gba_win_mb1_model` (0x426B78 + 0x18 = 0x426B90), which draws a quad and ends. On the host `gba_win_v` follows it. No run has reached it yet.
    - A scan of every `Gfx` array in `src` whose last command is no end or branch finds these two, and four of the title logo's local lists that its `#ifdef` cuts in two for the scan, each of which ends.
  - **The field's ids.**
    - `aFD_DrawBlock` opens each block's part as `(u32)(block->bz << 8 | block->bx)` (`ac_field_draw.c:448`).
    - The field draws the player's block and the eight around it (`draw_block_offset_table`, `ac_field_draw.c:206-232`). Next to the edge of a scene's blocks, `bx` or `bz` is -1, and the part id is `0xFFFFFFxx` or `0xFFFFFFFF`.
    - The kit takes a part id only below 2^24 (`sonar/emu64/gfx.h`, `SL_EMU64_TAG_PART`). Every other marker counts in `strays` and gives no part, so those blocks' draws take the field's ids.
    - Through a new game to tick 24000 the strays reach 228,958, all of them the field's.
  - **The message tables.**
    - `mMsg_Get_BodyParam` reads each of `forest_1st.arc`'s ten `*_data_table.bin` the same way: it copies 64 bytes to a `u32[16]` and uses the words natively as offsets and sizes (`m_msg_main.c_inc:283-298`). Only `string_data_table.bin` is converted today.
    - Unconverted, the choice menus (`select`, `m_choice_main.c_inc:185`) show "iiii" in place of their words. Letters' bodies, headers and footers (`mail`, `super`, `ps`, `m_handbill.c:472-480`) DMA from the wrong place or past ARAM. The special letters (`maila` to `mailc`, `psz`, `superz`, `m_handbill.c:677-708`) fail their size check and are not loaded.
  - **`fgnpcdata.bin`.**
    - It is 510 `mFM_fg_data_c` records of 0x206 bytes: the villagers' house rooms, read at every game start (`mSDI_StartInitAfter`, `m_start_data_init.c:571`) and in every villager house (`m_field_make.c:493-511`, `1775-1817`).
    - `mFM_SortFGData` stores each record's pointer at `fg_id - name_start` in a list of 536, with no upper bound (`m_field_make.c:84-104`). Unconverted, 502 of the 510 ids index past the list, the farthest 518,928 bytes past its start, worked out from the disc's records. Converted, every index is below 510.
    - The writes land somewhere in the heap and nothing fails at once. In the new game's run nothing shows it.
  - **The walls and floors.**
    - `player_room_wall.bin` is 71 records of 0x1020 bytes, and `player_room_floor.bin` 71 of 0x2020: each a 16-entry `u16` palette, then two and four 64 × 64 4-bit images (`aMI_WALL_BANK_SIZE` and `aMI_FLOOR_BANK_SIZE`, `ac_my_indoor.h:11-17`; `mRmTp_CopyWallData` and `mRmTp_CopyFloorData`, `m_room_type.c:2099-2152`).
    - Players' houses, shops, the arrange-room screen and the catalog draw them.
    - The palette's buffer also takes a player's own design, from a static table of `u16` in the host's order (`mNW_CopyOriginalPalette`, `m_needlework.c:292-331`). So the file's palettes must be the host's, as `pallet_boy.bin`'s and `face_boy.bin`'s are.
- **Found by a prototype.** It is the step built in the port, plus an input replay recorded for 9f (s13: a new game from the title's Start, the save choice at tick 1900, the name keyboards at 8735 and 10535, the station at 17194 and Nook's shop at 18769). It ran to tick 24000, with each fix added in turn:

  | Port | End | `refused` | `strays` | Hash at the end |
  |---|---|---|---|---|
  | 11d's (95912280) | SIGSEGV at tick 557 | | | |
  | the queue | tick 24000 | 614 | 228,958 | `3e8cf0139be680e3` |
  | and the lists and the field's ids | tick 24000 | 0 | 0 | `a83cf17a66a2baf5` |
  | and the nine tables | tick 24000 | 0 | 0 | `a83cf17a66a2baf5`, holes 262,470 to 252,880 |
  | and `fgnpcdata.bin`, the walls and the floors | tick 24000 | 0 | 0 | the same line |

  - **Every stage's play line** at tick 557 is 11d's (`hash 7a808f02087f4c1c`, `sound 4c7e56f94e94c11e`).
  - **The title left idle:**
    - With 11d's port, `--measure --ticks 7200` dies between ticks 5737 and 5751.
    - With the queue fixed, it reaches 7200 with nothing refused or stray, in 65 s on lavapipe and 4.6 s on an RTX 3090.
    - At tick 3600 the two runs' lines are the same, the sound's hash too. So the queue does not explain the noise heard at boot in `--window`, which stays open.
  - **The choice.** Frames of the save choice at ticks 1800 to 1875, before and after the tables, show "iiii" and then the choice's three lines. The other frames taken (7500 to 10600) were the same before and after. They missed Rover's choices.
- **Read in source:**
  - **`forest_2nd.arc`'s other members need nothing:**
    - `my_original.bin` and `needlework.bin` are texels; the e-Reader program after them is copied as bytes and written with `putLEWord` (`m_eappli.c:93-110`).
    - `npc_name_str_table.bin` and `message_data.bin` are text.
  - **The island's GBA files must stay the console's.** `d_obj_npc_stock_sch.bin`, `d_obj_npc_stock_scl.bin` and `d_bg_island_sch.bin` go only to a GBA. `mISL_int` and `mISL_short` reverse each word as they load and store it (`m_island.c:173-191`), which gives the same bytes on either host. Converting them would break what the GBA receives.
  - **`forest_1st.arc`'s other members need nothing:** the `*_data.bin` texts, read byte by byte, and `tex_boy.bin`'s texels.
- **Settled here:**
  - **The queue's buffer** is `static OSMessage msgbuf[0x80]` under `SONAR_PORT`, the size the queue was given. The console's declaration is kept in the `#else`.
  - **The two lists** each end `gsSPBranchList(<next list>)` under `SONAR_PORT`, with an `extern` of that list before them: `rst_win_mode` and `gba_win_mb1_model`. A branch runs the list the console ran on into and ends where it ends, without a copy of its commands.
  - **The field's part id** is `(u32)((block->bz & 0xff) << 8 | (block->bx & 0xff))`. A block at -1 takes 0xFF in its row or column. Blocks run from 0 to 6 and 0 to 9 (`BLOCK_X_NUM`, `BLOCK_Z_NUM`, `m_field_make.h:17-18`), and with the eight around them from -1 to 10. So no two blocks share a part.
  - **The tables and `fgnpcdata.bin`** are rules of the kinds that exist: `u32_table` for the nine, after `string_data_table.bin`, and `fg_data` for `fgnpcdata.bin`, first among `forest_2nd.arc`'s rules.
  - **The walls and floors are two new kinds**, `room_wall` and `room_floor`. A rule is a name and a kind (`archive.hpp`, `ContentRule`), and each file has one record size, so a kind per size keeps the rule as it is.
    - Each refuses a file that is not whole records.
    - Each swaps the 0x20-byte palette at each record's start as 16 2-byte entries, and keeps the texels after it.
    - A record is a palette and bytes, with no field to name, so a loop does it, as `palettes` does; a schema structure would add nothing.
  - **Versions:** `forest_1st.arc`'s recipe from 1 to 2, `forest_2nd.arc`'s from 2 to 3, and `ac::importer_version` from 3 to 4, with `main.c`'s mount.
    - The recipe's version is in the import cache's key only (`tools/import/import.cpp`, the key).
    - The importer's version is also what fs checks at mount (`SL_MOUNT_PACKAGE`). So only that one makes the port refuse a package of the old tables, with its message to import the disc again.
- **Files:**
  - `src/static/jaudio_NES/internal/dvdthread.c`;
  - `src/data/model/rst_win.c`;
  - `src/data/model/gba_win.c`;
  - `src/actor/ac_field_draw.c`;
  - `port/importer/import.cpp`, `import.hpp`, `archive.cpp`, `archive.hpp`;
  - `port/adapter/main.c`, its mount's version;
  - `port/tests/import_checks.hpp`, `import_disc_test.cpp`, `import_archive_test.cpp`, `measure_test.cmake`;
  - `port/CMakeLists.txt`, the measure test's comment;
  - `port/NOTES.md`.
- **Leaves out:**
  - **`famicom.arc`.** Its members are Yaz0, under a root that is not a `DATA` node. `famicom_init` declines to start on the port, so nothing reads them. Its three `.bti.szs` card images will need their headers converted after expanding, which converting in place cannot do; that is for when the emulator runs.
  - **The noise at boot.** The queue does not explain it (above). It stays in the port's open items.
  - **The walls and floors on screen.** No replay reaches a house yet. The import's check of every record proves the conversion, and 9f's town replay shows them.
  - **The replay.** The prototype's `--replay` and the s13 recording are 9f's. Here they are a check by hand.
- **Proof:**
  - **`ac_import_archive`.** The test's console archive gains `wall.bin`, two wall records, and `floor.bin`, two floor records, under rules of the new kinds. Each record's palette is swapped and its texels are kept, and every other byte as before. Refused: a wall file of one record and a byte, and a floor file of one wall record.
  - **`ac_import_disc`:**
    - its copy of the rules gains the new ones;
    - `import_checks.hpp` checks each record of a `room_wall` or `room_floor` file: its palette swapped as 2-byte entries, its texels the disc's, and the file whole records. It counts the records, which must be 71 of each;
    - the ten `forest_1st.arc` tables are checked word by word, and `fgnpcdata.bin` field by field, as their kinds are today;
    - the old package the test writes is at version 3, `ac::importer_version - 1`, and is refused by fs and by `ac_port` with the message to import again;
    - the test's comment names version 4.
  - **`ac_port_measure`** gains one run: the kit's `--measure --ticks 7200`, the title left idle past where 11d's port died. It must exit 0 with its three lines, the measured line at tick 7200, and nothing invalid, overflowed, refused, unowned or stray. It adds about 65 s on lavapipe.
  - **Unchanged:** the play line and `--validate`'s (`ac_port_play`), the goldens, and the other measured runs' lines.
  - **The decomp still matches:** `ninja` in the port's clone reaches `build/GAFE01_00/ok`; every edit is under `SONAR_PORT`.
  - **By hand**, with the prototype's replay on the step's port:
    - s13 to tick 24000 with nothing refused or stray;
    - the save choice's frames at 1800 to 1875 show its three lines.
- **Gates:** the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged; the decomp matching; the checks by hand above.
- **Docs:**
  - **The port's NOTES.md:**
    - The archives: the ten tables and `fgnpcdata.bin` converted, the walls and floors and their kinds, what stays the console's and why (the island's GBA files, the texts and texels), `famicom.arc` left out, and version 4;
    - The edits on the path: the DVD queue, the two lists, and the field's part ids as `(bz & 0xff) << 8 | (bx & 0xff)`;
    - Measured runs: the idle title run;
    - Open items: the noise at boot, not the queue's.
  - **`import.hpp`'s table and `archive.hpp`'s comment:** the new rules and kinds, and the refusal of a file that is not whole records.
  - **roadmap.md:** row 9f0 done; "Steps 2a to 7h, 9a, 9b, 9f0 and 11a to 11d are specified", and "Steps 11a to 11d are built after 9b and before 9c, and 9f0 after 11d".

#### Step 9f1: replay scripts and the town replay

- **Does:** a test can play a game. Three changes, and a replay of Animal Crossing's town that uses them:
  1. **`sl-replay`,** a sonarlib host tool. `sl-replay build <script> <recording>` builds a recording from a script: a text file of a controller's connections, presses and moves, each at a retrace. The recording is SLIR version 1, as `sl_input_replay_start` plays it today. The tool is generic: any port's tests write their input as text, in any profile.
  2. **The profiles' control names.** `ProfileDesc` names each of its buttons and axes, as the scripts write them.
  3. **The port's `--replay <recording>`,** headless. The run starts the input module, replays the recording from tick 0, and ends when the replay ends, with a `replay` line that names the scene.

  The town replay, `port/tests/town_replay.txt`, is a new game from the title's Start into the town, to tick 24000. `ac_port_replay` builds it and runs it.
- **Why:**
  - **No test has an input source.** Headless, the port never starts the input module, so every pad reads no controller. `ac_port_window` runs offscreen with no device events. So every port test ends at the title, its demo or play's first frame. The train, the name keyboards, the town and its houses reach no test. 9f0's faults were found only by a prototype's replay.
  - **A recording holds partitions, not times** (`replay.hpp`): what the game saw at each tick and each retrace. A recording built from a script needs no device, clock or window, and it replays the same headless at any rate.
  - **Headless, live input cannot be recorded deterministically.** The port's main thread only joins the game thread, and the game thread begins partitions in virtual time. A main-side feeder of device events would race the partitions. Recording live input, in a run paced so that it is deterministic, is 9f2's.
  - **A script is text a person reads, edits and reviews.** A recording is bytes. The tool checks the script and says which line is wrong.
- **Found by a prototype** (9f's survey; never committed): a script that a Python converter wrote into SLIR version 1, and `--replay` in the port. The script, s13, has 341 lines: Start at retrace 1000, then A every 80 retraces, the stick down at 1850 for the save choice, and a walk out of the station at 18650 to 18900. Run headless:

  | Tick | What the game shows |
  |---|---|
  | 557 | play's first frame, the title's demo |
  | 1060 | scene 28, after Start |
  | 1900 | the save choice |
  | 2478 | scene 19 |
  | 6198 | scene 15, the train |
  | 8735 | the name keyboard |
  | 10535 | the town-name keyboard |
  | 17194 | scene 7, the town's station |
  | 18769 | Nook |
  | about 23100 | the player free in front of the houses |

  - Start pressed at retrace 1000 reached the game at 1002: `padmgr` reads the pad at the retrace, and the game asks for it at its next frame.
  - One retrace a tick throughout: `SetGameFrame` left `sl_clock_set_retraces_per_tick` at 1.
  - With 9f0's fixes, two runs to tick 24000 gave the same limit line, `hash a83cf17a66a2baf5`, nothing refused or stray, in about 11 s each.
  - The choice cursor moves on the main stick or C-down, not the D-pad (`m_choice_main_normal.c_inc:13-110`), so the save choice is a stick move.
  - The converter wrote every tick's marker before any event, so the tick view never saw one. Animal Crossing reads the retrace view (`PADRead` → `sl_pad_read`, with `sl_pad_init(NULL)`), so the run did not show it. `sl-replay` places each event where live input places it (below).
- **Read in source:**
  - **Where live input puts an event.** `Input::begin_tick` applies the tick's events to the tick view. It also applies to the retrace view those the retrace view has not taken, and writes them to the recording before the tick's marker. `begin_retrace` applies and writes the rest (`input.cpp`, `begin_tick`, `begin_retrace`, `retrace_take`). At each tick boundary the runtime begins the tick, then its first retrace (`input.h`, Threads). So with R retraces a tick, tick k is begun before retrace k·R.
  - **The start.** `Input::init` puts every port at rest and disconnected, in the desc's profile. A recording's header holds both views' states and edges, and the lead (`replay.hpp`). `Player::start` checks the whole recording before it plays.
  - **The profiles have no names.** `ProfileDesc` holds the valid button bits, the sticks and the triggers (`profile.cpp`), and nothing names a control.
  - **The port.**
    - `main.c` calls `sl_input_init` only under `--window`.
    - Headless, the main thread creates the game thread and joins it.
    - `sl_runtime_start` begins tick 0 (`Runtime::start`), so a replay starts before it, on the game thread, with no partition begun.
    - `stop_at_limit`, a retrace callback, ends a headless run at its tick limit.
    - `ac_emu64_frame_submitted` prints the play line at play's first frame. It ends a headless run there unless the run is measured or takes goldens (`emu64_glue.c`).
    - `Save_Get(scene_no)` is the scene the game is in (`m_common_data.h`).
- **Settled here:**
  - **The script.** One statement a line. `#` starts a comment. Words are separated by spaces or tabs.
    - **Directives,** each at most once, before the first timed line:
      - `ticks <n>`, required: the recording holds ticks 0 to n-1. A replay of it ends when tick n begins.
      - `retraces-per-tick <n>`, by default 1: the recording holds retraces 0 to n·R-1.
      - `ports <n>`, by default 4: the recording's port count, which must equal the replaying module's.
      - `profile <name>`, by default `gamecube`: every port's profile, by its name in lowercase. Every port starts at rest and disconnected in it, as the module starts.
    - **Timed lines,** `<retrace> <port> <action>`, in retrace order. The retrace is a decimal count from the replay's start.
      - `connect` and `disconnect`: the port goes to rest, connected or not, in the profile.
      - `press <button>... <hold>`: each button goes down, and up `hold` retraces later.
      - `move <axis>=<value>... <hold>`: each axis goes to its value, and back to 0 `hold` retraces later.
    - **Names** are the profile's. The GameCube's buttons are `left`, `right`, `down`, `up`, `z`, `r`, `l`, `a`, `b`, `x`, `y` and `start`, and its axes are `stick-x`, `stick-y`, `substick-x`, `substick-y`, `trigger-l` and `trigger-r`.
    - **Values are the profile's,** as the game reads them. A stick's run from its `value_min` to its `value_max`, -128 to 127 on the GameCube, with y positive up. A trigger's run from 0 to its `max`, 255. A trigger's travel and its click are two controls, as in a recording, so a script that wants both writes both.
  - **Placement,** as live input places an event at a retrace's deadline:
    - retrace partition r takes the events at retrace r;
    - tick k takes the events at retraces up to k·R;
    - for each retrace r in order, the tool writes r's events, then the marker of tick r/R when R divides r, then r's marker.

    So an event at the first retrace of a tick reaches both views at that tick, before its marker, and one at another retrace reaches the retrace view first and the tick view at the next tick. For example, with `ticks 2`, `retraces-per-tick 2`, `ports 1`, `0 0 connect` and `1 0 press a 2`, the records, each marker with its delta, are: at retrace 0 the connection, TICK 1, RETRACE 1; at 1 A down, RETRACE 1; at 2 TICK 1, RETRACE 0; at 3 A up, RETRACE 1; then END.
  - **At one retrace,** the ends of holds come first, in the order of the lines that began them, then the retrace's lines in the script's order. An event that changes nothing, such as an axis moved to the value it has, is not written, as the main side writes none.
  - **Refused,** with `<script>:<line>: <reason>` and exit 1, and no recording written:
    - an unknown directive, action, button, axis or profile; a directive after a timed line, or twice; no `ticks`;
    - a number that is not one, a port of the recording's count or more, `ticks` or `retraces-per-tick` 0, or their product 2^32 or more;
    - a line at an earlier retrace than the line before it;
    - a retrace, or the end of a hold, past the recording's last retrace, n·R-1;
    - a hold below 1;
    - a button pressed while held, or an axis moved while a move holds it;
    - a press or move on a disconnected port;
    - a connected port connected, or a disconnected one disconnected;
    - a connect or disconnect while a hold on the port runs;
    - a value outside its axis's range.

    Usage errors exit 2. A recording that cannot be written prints `sl-replay: <recording>: <reason>` and exits 1. Success prints `sl-replay: <recording>: <ticks> ticks, <retraces> retraces, <events> events` and exits 0.
  - **The bytes are the module's own writer's.** The tool feeds its events and markers to `RecordWriter`, which `Input` records with, and writes the file once the script is whole.
  - **The names** are tables in each profile: a name for each valid button bit, and one for each axis in order. Lowercase, unique within the profile.
  - **`--replay <recording>`:**
    - It is headless. With `--window`, `--goldens`, `--measure`, `--diff` or `--reference` it is a usage error. `--validate`, `--ticks` and `--qrand-seed` go with it.
    - `main` reads the file whole before the game thread starts. A file it cannot read ends the run with exit 1.
    - `main` calls `sl_input_init(NULL)`: four GameCube ports, each disconnected until the recording connects it.
    - The game thread calls `sl_input_replay_start` before `sl_runtime_start`. A file that is not a recording, or one with another port count, ends the run with exit 1.
    - No tick limit applies unless `--ticks` gives one. With `--ticks` the limit line ends the run, with exit 1, as today.
    - `stop_at_limit` ends the run once the replay has ended, before it checks the limit: `ac_port_report("replay")`, then exit 0. The replay ends when the tick after its last begins, so the line's tick, which counts the ticks begun, is the recording's ticks + 1.
    - `ac_replay_enable` tells `emu64_glue.c` the run replays. Play's first frame prints the play line and the run goes on. Each line the run prints ends ` scene <n>`, from `Save_Get(scene_no)`. Other runs' lines are unchanged.
  - **The town replay** is s13 in the script's form: `ticks 24000`, `0 0 connect`, `press a 6` for `press A 6`, and the three stick lines as moves (`1850 0 move stick-y=-100 8`, `18650 0 move stick-x=100 40`, `18700 0 move stick-y=-100 200`). Lines whose hold would end at retrace 24000 or later are left out. Comments name the milestones. It plays at the headless calendar, 2001-12-14; its date is 9f4's.
- **Files:**
  - **sonarlib:**
    - `tools/replay/main.cpp`, `script.cpp`, `script.hpp`;
    - `tools/CMakeLists.txt`;
    - `src/core/input/profile.hpp`, `profile.cpp`: the names;
    - `tests/unit/tools/replay_test.cpp`, `tests/unit/core/input_profile_test.cpp`, `tests/CMakeLists.txt`;
    - `docs/platform.md`, `docs/architecture.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/main.c`, `emu64_glue.c`, `ac_port.h`;
    - `port/tests/town_replay.txt`, `port/tests/replay_test.cmake`;
    - `port/CMakeLists.txt`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **Recording live input,** `--replay` under `--window`, a recording's start (the program and build, the calendar, the port's data, the settings and saves), and settings changed with their tick: 9f2.
  - **`--measure` with `--replay`,** and state hashes: 9f3. **`--goldens` with `--replay`,** and the town past Nook: 9f4.
  - **A recording printed as a script.** No recording made live exists yet to read. It comes with 9f2's, if they need it.
  - **Retraces relative to the line before**, as the prototype had. Each line names its retrace, so a line read alone says when it runs, and moving one line moves no other.
  - **Dolphin's movies,** for the Dolphin traces of the same replays that the M6 exit asks for: decided with 9f3's dumps.
- **Proof:**
  - **`tools_replay`,** new, unit tier:
    - "a script's recording has the documented bytes": the example above, and a script on two ports with a move, each byte worked by hand;
    - "a script's recording replays as the script says": a script of presses, moves, connections and holds on two ports, played through an `Input` of the test's own. At each tick and each retrace, both views' states, edges and axes are what the script gives at that partition, with R 1 and R 2;
    - "events at one retrace keep their order": a hold's end and a press of the same button at one retrace give a release and a press in that partition; an axis moved to its value writes nothing;
    - "each refusal names its line": every refusal above, its line number and reason;
    - "sl-replay builds, refuses and reports usage": the binary on a script (exit 0, its line and file), on a refused script (exit 1, no file), and with no arguments (exit 2).
  - **`core_input_profile`** gains "every profile names each control once": each valid button bit and each axis named, the names lowercase and unique, and no name for an invalid bit.
  - **`ac_port_replay`,** new, skipped without the disc as `ac_port_play` is:
    - `sl-replay` builds the town replay into the test's directory;
    - `ac_port --replay` runs it twice and once with `--validate`, each to exit 0 with the replay line at tick 24001;
    - the three replay lines are the same, and their scene is 7;
    - nothing refused, stray, unowned, invalid or overflowed; the GX counts 0; instances, audio and the DSP above 0;
    - the play line, at tick 557, is the line `ac_port` prints without a replay, but for its scene.
  - **Unchanged:** the port's other lines, its goldens and `ac_seam_audit`'s counts; sonarlib's tests.
  - **The decomp still matches:** `ninja` in the port's clone reaches `build/GAFE01_00/ok`.
- **Gates:** sonarlib's dev, ci-clang and clang-format; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged; the decomp matching.
- **Docs:**
  - **platform.md,** Recording and replay: replay scripts, `sl-replay` and the script's form.
  - **architecture.md:** `sl-replay` among the tools.
  - **The port's NOTES.md:** `--replay`; the town replay, its milestones and what it reaches; Input (headless): the module runs only with `--replay`; the tests.
  - **The port's README.md:** the usage line.
  - **roadmap.md:** row 9f1 done; "Steps 2a to 7h, 9a, 9b, 9f0, 9f1 and 11a to 11d are specified".

#### Step 9f2a: deterministic windows

- **Does:** a window can run deterministic. The run is the one a headless run makes from the same start and input, frame for frame, while the player watches it at the game's speed. Two changes in sonarlib and one in the port:
  1. **Paced virtual time.** `sl_runtime_desc` gains `paced`. With `deterministic`, a wait that moves virtual time to a deadline first waits for the host clock to reach that deadline's time on the run's schedule. Virtual time still moves only to deadlines, so the game observes what an unpaced run gives it. Only when it happens on the host changes.
  2. **Frames on the runtime's clock.** `sl_window_frame_begin` returns the frame's time on the runtime's clock, which `sl_clock_alpha` takes. In real time that is the host's time, as today.
  3. **The port's `--replay` under `--window`.** The run is deterministic and paced, from the headless run's start: the headless calendar, no cards, and os's settings at their defaults. It ends at the replay's end with the replay line and the window line. `--unpaced` runs it as fast as it can, for tests.
- **Why:**
  - **A window run is real time.** Its game reads the host's time through `OSGetTime`, the alarms, the audio device and the retraces, so two window runs of one replay differ. 9f2's survey ran a 3400-tick replay that loads a saved town, twice in a window, in real time:
    - Both runs reached the town at tick 3163, one tick after the headless run.
    - Their frame hashes, GX bytes and sound differed from each other's and from the headless run's. They wrote the card 14 and 16 times, against 8 headless, and loaded the town on the host's date.
    - They reached the title's demo earlier than headless and the Chief's talk later. The boot's menu waits up to 5 s of `OSGetTime` (`initial_menu.c`). On the window's slow first frames that wait likely ends in fewer ticks.
  - **A deterministic window today runs unpaced.** Game-thread mode refuses nothing, so the game runs as fast as the host lets it. A player cannot watch that. Live input would land in whichever partition is open, so it cannot be recorded (9f2b).
  - **Alpha needs one clock.** `sl_window_frame_begin` returns the host's time, and `sl_clock_alpha` compares it with the ticks' times on the runtime's clock. In virtual time the two clocks differ.
  - **The jump holds the runtime's lock.** A host wait at that point would stall the main thread's alpha, pause and tick queries for up to a retrace.
- **Found by a prototype** (never committed). The port's `--replay` was allowed under `--window`. The run was deterministic at the headless calendar, with no save store, no cards and os's settings unbound. The audio device ran at the console's rate, and `stop_at_limit` told the present loop to end. The library was unchanged, so the run was unpaced. The town replay, offscreen on lavapipe, ran twice:
  - Both runs' play lines at tick 557 and replay lines at tick 24001 were the headless run's, byte for byte. That covers the frame hash `a76b6a2c0c2453ee`, the GX counts, and the sound's frames and hash. So the GPU sink's frames hash as the null sink's, and the device sink at the console's rate carries the null sink's samples.
  - Each run took 70 to 75 s, against 9 s headless.
  - `stop_at_limit`, kept as a retrace callback that no longer exits, printed the replay line again at each retrace until the loop ended. Here it prints once.
  - A gamepad plugged into the host appeared as a device. A replay holds the partitions, so live input waits behind it. A test that records (9f2b) must keep the host's devices out.
- **Read in source:**
  - **One place moves virtual time.** It is `Runtime::wait`'s virtual branch, at a fixed point:
    - it holds the CPU;
    - it computes the deadline again;
    - it jumps (`clock_.sleep_until`), with the runtime's lock held throughout.

    The idle driver (`idle_retrace`) waits through it too. So one place paces the ticks, the retraces, the alarms and the idle driver. `block` shows the pattern for a host wait: lock released, sleep, lock taken again.
  - **A wait for a deadline is at most a retrace ahead.** The deadline is the next retrace's, the next tick's or the caller's, whichever is earliest. Retraces never run ahead of the ticks (`runtime.h`).
  - **What the game observes, beyond input and settings, already follows virtual time:**
    - **Audio** with alarm pacing runs a fixed number of frames a tick in deterministic mode. The device sink drops a frame's output while more than twice the latency is queued, and plays silence when dry (`audio.h`, Pacing). `sl_audio_get_mix_stats` counts the output at the output rate before the sink drops anything (`Engine::count_output`). So with the console's rate as the output rate, the stats are the null sink's.
    - **fs** completes reads at the boundary, at virtual time.
    - **Render's** waits delay only the host.
  - **The window's limiter** schedules frame *n* at anchor + *n* periods. A frame up to one period late begins at once; one more than a period late starts a new schedule (`pacer.hpp`).
  - **The two clocks.**
    - `sl_window_frame_begin` returns the pacer's host time (`window.cpp`). Callers pass it to `sl_clock_alpha`, or to `sl_runtime_run`'s alpha, which take the runtime's clock (`runtime.h`).
    - Callback mode refuses a window when deterministic (`sl_runtime_run`). Game-thread mode refuses nothing.
  - **Settings no code registered** are kept as they are and written back unchanged (`settings.h`). So a run that leaves os's settings unbound keeps the player's.
  - **The port** (`main.c`):
    - `window` decides both deterministic flags and the calendar.
    - `--replay` with `--window` is a usage error.
    - `stop_at_limit` is registered only headless.
    - Under `--window` the run opens the save store, binds os's settings and the cards' settings, and starts the audio device at its own rate.
    - `check_assignments` refuses a `--set` that names a setting nothing registers.
- **Settled here:**
  - **`paced`.** `sl_runtime_desc` gains `int32_t paced`. Nonzero needs `deterministic`; otherwise `sl_runtime_start` returns `SL_ERROR_INVALID_ARGUMENT`. `sl_os_desc` gains nothing, since os reads the same virtual time.
  - **The schedule.** A paced run keeps an offset, host time minus virtual time, set when the runtime starts. A deadline's host time is the deadline plus the offset.
  - **The wait.** In the virtual branch, before the fixed point opens, the run checks the deadline's host time. If it is still ahead of the host, the run sleeps on the host until then, with the runtime's lock released and the CPU not held. It then goes round the loop again: running, paused, ticks due and the deadline are checked anew.
    - Once the CPU is held, the deadline is computed again, as today. If its host time is still ahead, because another thread changed the clocks, the fixed point ends and the loop goes round.
    - Virtual time never moves ahead of the schedule.
    - A sleep lasts at most a retrace period, so `sl_runtime_stop` waits at most that long for it.
  - **Late.** If the host is more than one retrace period past the deadline's host time at the jump, the schedule moves: the offset becomes host now minus the deadline. The run then slows instead of hurrying through the time it missed, as the window's limiter does. Up to one period late, time jumps at once and the schedule holds.
  - **Pause.** Resuming sets the offset again, so a paced run never catches up its paused time.
  - **Real time and unpaced runs** do not change.
  - **Frames.** `sl_window_frame_begin` returns the frame's time on the runtime's clock:
    - in real time, the host's;
    - in a paced run, the host's minus the offset;
    - in an unpaced run, `sl_runtime_time_ns`;
    - with no runtime running, the host's.

    Callers compute alpha from it as today. A paced run's alpha is then that of the time the image is shown.
  - **Callback mode** still refuses a window when deterministic (Leaves out).
  - **The port's options:**
    - `--replay` goes with `--window`. `--goldens`, `--measure`, `--diff` and `--reference` stay refused with `--replay`. `--user-dir`, `--set`, `--ticks`, `--validate` and `--qrand-seed` go with it.
    - `--unpaced`: only with `--window` and `--replay`; anywhere else it is a usage error.
  - **A window replay starts as the headless run does:**
    - The runtime and os are deterministic, the runtime paced unless `--unpaced`.
    - The calendar is the headless one, 2001-12-14 12:00.
    - No save store, and no card bound to a slot, so the slots are empty, as headless.
    - `sl_os_settings_bind` is not called, so os's settings stay at their defaults, as headless. The player's stay in the settings file unchanged.
    - The window's, the audio's and the input's settings, the overlay, `--user-dir` and `--set` act as in any window run. A `--set` naming one of os's settings or the cards' is a usage error, as one naming a setting nothing registers is.
  - **Audio:** the device sink, with the console's rate, 32029 Hz, as its output rate. The line's audio fields are then the headless run's. The platform resamples to the device.
  - **Input:** the window's `sl_input_init`, once. The replay starts on the game thread before the runtime, as headless. Live input, a keyboard or a gamepad, waits behind the replay.
  - **The end:**
    - `stop_at_limit` is registered for every replay.
    - At the replay's end it prints the replay line once. Headless, it then exits as today. In a window it sets a flag that the present loop reads.
    - The loop then ends: the settings are saved, the window line is printed, and the run exits 0.
    - With `--ticks`, or when the window is closed, a window replay ends as any window run does, with the window line.
  - **Other window runs stay real time.** Deterministic mode delivers interrupts only at fixed points, and how play runs that way is not measured. 9f2b measures it with its recording runs, and decides for them.
- **Files:**
  - **sonarlib:**
    - `include/sonar/runtime.h`: `paced`, and deterministic mode's paragraph;
    - `include/sonar/window.h`: `sl_window_frame_begin`'s time;
    - `src/core/runtime/runtime.hpp`, `runtime.cpp`: the schedule, the wait, the late rule, resume, and the host-to-runtime time;
    - `src/core/runtime/runtime_api.cpp`: `paced`;
    - `src/core/runtime/window.cpp`: `frame_begin`;
    - `tests/unit/core/runtime_test.cpp`, `tests/unit/core/window_test.cpp`;
    - `docs/time-and-interpolation.md`, `docs/platform.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/main.c`;
    - `port/tests/title_replay.txt`, `port/tests/window_replay_test.cmake`;
    - `port/CMakeLists.txt`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **Recording live input,** the device script, `--record`, a recording's start, settings with their tick, the clock offset at a tick, and host devices kept out of tests: 9f2b.
  - **Saves in replays,** the memory store seeded from them, the card's busy result and the port's save faults: 9f2c. Until then a window replay has no cards, as a headless one has none.
  - **Callback mode's window in deterministic mode.** No program needs it yet. Its loop waits for images in `sl_window_frame_begin` between virtual waits, and making that work is specified when a program needs it.
  - **Window runs without a replay** stay real time (above).
- **Proof:**
  - **`core_runtime`** gains cases on a virtual clock paced by a host clock of the test's own. Its sleep moves it to the time asked, and the test can move it ahead:
    - "a paced run's virtual time is the unpaced run's": the same ticks, retraces, tick hooks and partitions, at the same virtual times, as an unpaced run;
    - "a paced run moves time no earlier than its schedule": at each jump the host clock has reached the deadline plus the offset;
    - "a paced run more than a period late moves its schedule": with the host moved half a period ahead, the next jumps come at once and the offset holds. With it moved three periods ahead, the offset becomes host now minus the deadline;
    - "resume sets a paced run's schedule again": the host moved a second ahead while paused, and the next tick's host time is a tick after the resume;
    - "a paced wait leaves the runtime free": while the tick thread sleeps on the host, another thread's `alpha`, `pause`, `resume` and `current_tick` return, and `stop` returns within the sleep;
    - "the C API refuses paced without deterministic": `sl_runtime_start` returns `SL_ERROR_INVALID_ARGUMENT`.
  - **`core_window`** gains "a frame's time is on the runtime's clock":
    - in real time it is the host's, as before;
    - with a paced deterministic runtime it is within one tick of `sl_runtime_time_ns`, and `sl_clock_alpha` of it lies in [0, 1];
    - with no runtime it is the host's.
  - **`ac_port_window_replay`,** new, skipped without the disc or lavapipe, as `ac_port_window` is. It runs offscreen, on the dummy audio driver:
    - `sl-replay` builds the town replay and `port/tests/title_replay.txt`. That script is `ticks 1200`, `0 0 connect` and `1000 0 press start 6`: the title, Start, and scene 28 at tick 1060.
    - The town replay runs headless, then under `--window --unpaced`. The window run exits 0. Its play line and its one replay line are the headless run's. Its window line follows, with no cards.
    - The title replay runs headless, then under `--window`, paced. The window run exits 0, its replay line is the headless run's with scene 28, and it takes no less than 20 s, 1200 ticks at 60000/1001 Hz.
    - Each of these is a usage error: `--unpaced` without `--replay`, or without `--window`; and a window replay with `--set sonar.system.progressive_scan=true`.
  - **Unchanged:**
    - `ac_port_replay`, and `ac_port_window`, whose runs stay real time;
    - the port's other lines, its goldens and `ac_seam_audit`'s counts;
    - sonarlib's other tests.
  - **The decomp still matches:** `ninja` in the port's clone reaches `build/GAFE01_00/ok`.
- **Gates:** sonarlib's dev, ci-clang and clang-format; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged; the decomp matching.
- **Docs:**
  - **runtime.h:** `paced`. The deterministic mode paragraph gains paced runs.
  - **window.h:** `sl_window_frame_begin` returns the runtime's clock.
  - **time-and-interpolation.md:** the window's frame time on the runtime's clock, and a paced run's schedule with its late rule.
  - **platform.md:**
    - Deterministic mode gains paced runs: presentation, audio output and input sampling stay on the host, and virtual time follows it.
    - The audio row says what `audio.h` says: a fixed number of frames a tick, with the device's drift dropped or filled with silence, not resampled.
    - Replay scripts' last paragraph names 9f2b and 9f2c.
  - **The port's NOTES.md:** `--replay` in a window and its start; the window replay test.
  - **The port's README.md:** the usage line with `--unpaced`.
  - **roadmap.md:** row 9f2a done; "Steps 2a to 7h, 9a, 9b, 9f0, 9f1, 9f2a and 11a to 11d are specified".

#### Step 9f2b: recording live input

- **Does:** a window run records its input, and the recording replays headless and in a window to the record run's line. Five changes in sonarlib and one in the port:
  1. **A device script.** A test gives the input module device events at given retraces, as a window's pump would: devices added and removed, presses, releases and moves. They go through the bindings, the profiles and the ports as a player's do. A script also sets settings at given retraces.
  2. **Recordings that carry their start.** SLIR version 2 adds the program, the packages, the calendar, the settings in effect and the port's own data. A replay checks the packages, warns on another program, and gives the port what it needs to start as the record run did.
  3. **Settings with their tick.** A recording holds each change to a setting that changes the simulation at the tick boundary it applied at, and a replay applies it there. While a replay runs, the player's own changes to those settings wait.
  4. **The clock offset at a tick.** `sonar.system.clock_offset` applies at the tick boundary, as os's other settings do, not at once.
  5. **The end at a boundary.** `sl_input_record_stop` during a run ends the recording at the next tick boundary, after that boundary's settings.
  6. **The port's `--record` under `--window`,** with `--input-script` for tests. A record run is deterministic and paced, so the player plays at the game's speed while virtual time follows the host.
- **Why:**
  - **Nothing records a window run.** 9f2a made a window run deterministic, but only to play a replay. The port has no `--record` and never calls `sl_input_record_start`.
  - **No test has a device.** Offscreen SDL delivers no host key or pad events. `sl-replay` writes a recording directly, past the devices, the bindings and the profiles. A test of recording needs input that takes the player's way.
  - **A recording misses what else sets the run.** It holds only the partitions, so its replay starts at the port's defaults. The record run's calendar, settings and random seed are not in it, and its replay differs whenever one of them differs (Found by a prototype).
  - **The clock offset reaches the game mid-tick.** It applies at once from the main thread, so where it lands depends on the host.
  - **settings.h promises it.** `SL_SETTING_APPLY_TICK` says replays record each change with its tick. `replay.hpp` says settings are not recorded.
- **Found by a prototype** (never committed). The library gained a device script, delivered by the main thread's input update a step at a time with a lookahead in virtual time, and a gate on host devices. The port gained `--record` and `--input-script` under `--window`: deterministic, paced unless `--unpaced`, at the headless calendar, with no saves, no cards and output at 32029 Hz. The recording started before `sl_runtime_start` and stopped in `stop_at_limit`. Every run was offscreen on lavapipe: 1200 ticks of the title, from a script of the title replay's inputs, a gamepad added at retrace 0, Start pressed at 1000 and released at 1006. The reference is 9f2a's title replay headless: hash `6d2e426946e115d2`, scene 28 at tick 1060.
  - **The recording replays.** The recording stopped at the retrace callback where the tick count reached N, and the line was printed one retrace later, where a replay of it ends. The record run's line was then the reference, byte for byte, in 20.6 s. Its recording (`2d8b18b3bbc79afd`) replayed to the same line headless in 0.45 s, and in a window in 21.2 s paced and 3.7 s unpaced.
  - **A step delivered from the main thread lands late, or anywhere.**
    - Paced, with no lookahead or one period's, every press landed one partition late, at 1001 and 1007, the same in each run. The pump during tick 999 saw an alarm's time 1 ns before tick 1000's, so one period's lookahead fell 1 ns short.
    - Unpaced, the pump lagged the game by a varying amount. Presses landed 1 to 4 ticks late, and runs with no lookahead or two periods' differed from each other.
    - Only a lookahead of 1 s was right in every run. That holds only because an unpaced run went about 6.7 times as fast as the host's time, which nothing guarantees.
    - `push` keeps event times in order: it clamps each to the last time sent. A step pushed a second ahead would hold every live event up to a second.
    - A device added at retrace 0 never reached tick 0, since `sl_runtime_start` begins tick 0 before any pump. It landed at tick 1, once at 6. The line held, but the recording's bytes changed.
  - **All at once is exact.** The whole script pushed in one go, each step stamped at its retrace's virtual time, put Start at 1000 and 1006 and gave the reference line. Two unpaced runs made identical recordings (`c2aa89d30d5c8c29`). The add landed at tick 1 only because the prototype pushed after the start.
  - **Host devices.** Offscreen SDL still announces a keyboard, a mouse and the host's real gamepad. Let in, the host's pad took port 0 and the script's took port 1. The game ignored its Start, and the run ended at scene 33 (`eb8f514b7c2e39a5`). With every host attach refused while a script is loaded, the script's pad took port 0.
  - **Settings.** A `--set` in the record run reached its line but not its replay's:
    - the clock offset at 12 hours changed the line (`59ffb3d7900dbd74`), and so did `progressive_scan` (`a8dbd33b35978e45`, scene 33, the game's progressive prompt taking Start). `sound_mode` and `language` changed nothing in these 1200 ticks;
    - the replay leaves os's settings unbound, so it had the defaults;
    - a script step that set the clock offset at retrace 300 landed at the boundaries of ticks 305 and 302 in two runs, which then differed from each other.
  - **Version 2 fixed each case.** The prototype applied the clock offset at a tick, wrote the TICK settings in effect at the start (six, 185 bytes) and each change at its boundary, and applied both in the replay. Each record line above was then its replay's, headless and in a window. 9f1's title replay, version 1, still played to the reference. The change at retrace 300 landed at tick 303 and replayed there.
  - **The order within a tick matters.** Tick n's retrace callbacks run before tick n's boundary, so a change at boundary n reaches the game after them, in the record run and its replay alike. A recording stopped in a retrace callback, as the prototype's was, loses a change at the last tick's boundary.
  - **Pacing holds.** Ten paced record runs moved their schedule 7 or 8 times (501 to 669 ms in all) in their 20 s, dropped no audio and played no silence, at 32029 Hz. Each ended about as long after its ticks' time as its late moves took. A real-time window run of 1200 ticks dropped 2313 frames and played silence 9 times.
- **Read in source:**
  - **The input queue** (`input.cpp`):
    - `push` clamps each event's time to the last time sent, so times only grow. A full queue coalesces into the port's pending state.
    - `device_add`, `device_remove` and `device_event` each send the device's changes: a connection event, then one event for each changed button and axis.
    - `begin_tick` and `begin_retrace` take staged events up to their deadline. A later event stays queued, so an event stamped ahead waits for its partition.
    - The queue holds 4096 events by default.
    - A keyboard goes to the keyboard's port, a gamepad to the first free port.
  - **The synthetic backend** (`synthetic_backend.hpp`), internal to the library, holds steps of device adds, removes and raw events with their times, and delivers those due through the C API. Its 16 devices are the script's own numbers.
  - **The order within a tick** (`runtime.cpp`, `runtime_api.cpp`):
    1. `begin_tick`: input's tick partition and the TICK marker;
    2. the retrace: input's retrace partition and the RETRACE marker;
    3. the fixed point delivers the interrupts, so tick n's retrace callbacks run;
    4. the tick hook, `run_tick_boundary(n)`: the dump, render, `settings_apply(TICK)`, fs's dispatch.

    `sl_runtime_start` begins tick 0 itself. A deterministic run's virtual time starts at 0, and retrace r's time is `sl_rate_time_ns` of the video rate and r.
  - **Settings** (`settings.hpp`): a slot holds its default, its stored value, its override, the value in effect and a pending one. Its target is the override, else the stored value, else the default. `apply(mode)` puts that mode's targets in effect. A load applies at once. Setters work from any thread; overrides and registration from the main thread.
  - **The settings that reach the game:** os's five console settings are TICK (`time.cpp`), as are the cards' (`memcard.cpp`). The clock offset is registered with no apply mode, so NOW, and hidden; `sl_os_set_ticks` sets it and stores it. Volume and rumble strength are NOW and act only on the host.
  - **The window's devices** (`window.cpp`): `WindowSystem::attach`, called only from the pump, adds each device to input and sends its state. Before the runtime runs, `TimeMap` stamps events with the host's time. `WindowSystem::rumble` reaches a host pad only for the device that pad was added as.
  - **What a recording can carry:** a package's importer id, version and tables hash (`package_format.hpp`); the build id, from `dump::image_layout`, on ELF only; `sl_init_desc`'s app name, port version and package version; `sl_api_version`. os keeps no calendar: `sl_os_start` turns `start_calendar` into ticks at once (`cpu.cpp`).
  - **SLIR version 1** (`replay.hpp`): the header, then records: END, the TICK and RETRACE markers, buttons, axes and connections. Tag 0x03 is free. The writer is the module's own, which `sl-replay` uses too.
  - **The port** (`main.c`): `sl_input_init` comes after `sl_os_start`. The replay starts on the game thread just before `sl_runtime_start`. A replay leaves os's settings unbound. `ac_port_rnd_seed` returns `--qrand-seed`'s seed, else the tick. The present loop ends at the window's close, `--ticks` or the replay's end.
- **Settled here:**
  - **The device script:**
    - **The API:**
      - `sl_input_script_desc { const char* text; size_t size; sl_rate video_rate; }`, a zero video rate meaning 60000/1001 as `sl_runtime_desc`'s does;
      - `sl_input_script_error { uint32_t line; const char* message; }`;
      - `sl_input_script_load(desc, error)` and `sl_input_script_loaded()`, on the main thread, after `sl_input_init` and before the runtime starts.
    - **Lines:** a step a line. `#` starts a comment, CR LF is allowed, and a blank line is skipped. Retraces never decrease from one line to the next.
      - `<retrace> <device> add gamepad` or `add keyboard`, and `<retrace> <device> remove`. A device is 0 to 15, the script's own number.
      - `<retrace> <device> press <control>` and `release <control>`. A control is input.h's name after its prefix, lowercase with hyphens: `south`, `start`, `dpad-up`, `a`, `return`, `space`.
      - `<retrace> <device> axis <axis> <value>`: `left-x`, `left-y`, `right-x` and `right-y` from -32768 to 32767, `left-trigger` and `right-trigger` from 0 to 32767.
      - `<retrace> set <key>=<value>`, the value as `sl_settings_set_text` reads it.
    - **Delivery:** the load checks the whole script first. It then pushes every device step at once, through the synthetic backend's steps and the C API, each stamped at its retrace's virtual time. So each lands in its retrace's partition and its tick's, paced or not, and retrace 0 is reachable. Mouse is left out.
    - **A `set` step** is made on the game side, with `sl_settings_set_text`, at the boundary of the first tick whose partition takes its retrace: tick r, with a retrace a tick. It comes before `settings_apply(TICK)`. Its key and value are checked at the load.
    - **Refusals:**
      - `SL_ERROR_INVALID_ARGUMENT`, with the line and why, for a malformed line, an unknown control, axis or key, a value out of range, or a retrace before the line before's;
      - `SL_ERROR_BUSY` while the runtime runs, a script is loaded, a device is attached or a replay is active;
      - `SL_ERROR_NOT_INITIALIZED` before `sl_input_init`;
      - `SL_ERROR_OUT_OF_MEMORY`, with nothing pushed, when the script could send more events than the queue has free: its device steps times one more than the largest profile's buttons and axes.
    - **The runtime:** with a script loaded, `sl_runtime_start` returns `SL_ERROR_INVALID_ARGUMENT` unless the run is deterministic at the script's video rate. `sl_input_replay_start` returns `SL_ERROR_BUSY`.
    - **No host devices:** while a script is loaded, `WindowSystem::attach` adds nothing to input, so the host's keyboard and pads take no port. A window's event before the runtime runs is stamped 0, not the host's time, so it can hold back no later event.
  - **SLIR version 2:**
    - **The start block** follows version 1's header and lead: a varint count of chunks, each a 4-byte id, a varint length and its bytes. A reader skips a chunk it doesn't know, and a known chunk twice is invalid. A string is a varint length and its bytes.
      - `PROG`: a varint API version, the app name, the port version, the package version, and the build id's bytes;
      - `PKGS`: a varint count, then each mounted package's mount name, importer id, varint importer version and u64 tables hash;
      - `CLOK`: the start calendar's fields as `sl_os_calendar` has them, the year zigzag;
      - `SETS`: a varint count, then each key and value, as `sl_settings_set_text` reads it, for every registered TICK setting's value in effect at the start;
      - `PORT`: the port's bytes.
    - **Record 0x03, SETTINGS:** a varint count, then each key and value. Its tick is the last TICK marker's before it, and a tick has at most one. It holds the TICK settings whose value in effect that boundary changed, and those registered since the boundary before, with their values.
    - The writer writes version 2, and the player plays versions 1 and 2. `sl-replay build` writes version 2 with an empty start block.
  - **`sl-replay show RECORDING`** prints the version, the port count, and the counts of ticks, retraces and events; then each start chunk; then a line an event, `event <n> tick <t> retrace <r> port <p> <control> down|up`, axes and connections alike, and `settings tick <t> <key>=<value>`.
  - **Recording:**
    - `sl_input_record_desc` gains `const void* port_data` and `size_t port_data_size`, copied at the start.
    - `sl_input_record_start` writes the start block from what the library knows: the program from `sl_init_desc` and the build, the packages fs has mounted, the calendar os started at, and the TICK settings in effect.
    - `sl_input_record_stop`, while the runtime runs, returns `SL_OK` and ends the recording at the next tick boundary, after that boundary's SETTINGS record. With no runtime running it ends at once, as today. When `sl_runtime_stop` comes first, the recording ends there, with no SETTINGS record after the last boundary (settled in the build: otherwise a stop pending at the runtime's stop left an empty recording).
    - New `sl_input_record_status()`, any thread: `SL_ERROR_NOT_FOUND` when nothing has been recorded, `SL_ERROR_BUSY` while recording or ending, `SL_OK` when it ended with every write done, `SL_ERROR_IO` when one failed.
  - **Replay:**
    - New `sl_input_replay_read_info(data, size, sl_input_replay_info*)`, any thread, reading only the bytes. The info holds the version and the port count; `has_program`, with the API version, the app, port and package versions (64 bytes each) and the build id; `has_calendar`, with an `sl_os_calendar`, so input.h includes os.h; and `port_data`, a pointer into the bytes, with its size.
    - `sl_input_replay_start` may also be called on the main thread before the runtime starts. It returns `SL_ERROR_VERSION_MISMATCH` when a recorded package is not mounted under its name with the same importer, version and tables hash. It logs a warning when the program is another. It gives the recorded settings to the settings store's replay layer.
  - **The replay layer:**
    - A setting's target becomes the replayed value, else the override, else the stored value, else the default. A replayed value for a setting not registered is kept by key and taken at its registration.
    - While a replay runs, a TICK setting the recording doesn't name holds its default, so a version 1 recording replays at the defaults.
    - Before the runtime starts, the layer applies at once; while it runs, at the next boundary.
    - At boundary n, the player sets the layer from tick n's SETTINGS record, with a cursor of its own, before `settings_apply(TICK)`.
    - The player's own changes while replaying are stored but not applied. The overlay shows them as it shows any pending change.
    - The replay's end drops the layer, and the targets apply at the next boundary.
  - **The clock offset applies at TICK.** `sl_os_set_ticks` and `sl_os_settings_set` still act at once and store the value, which the next boundary applies unchanged. `sl_os_settings_set` stores only the fields it changes, and during a replay neither stores anything, since the recording gives the same change at that boundary (settled in the build: the dolphin_os kit's read-modify-write for an SDK call that sets one field writes every field back, which stored a `--set` override in play and a record run, and the replayed values in a window replay, as the player's, and the port saved them to the settings file). os keeps the start calendar it resolved, and fs a list of the packages mounted, both internal.
  - **The boundary** (`run_tick_boundary`):
    1. the dump, render;
    2. input before: the replay's settings and the script's `set` steps;
    3. `settings_apply(TICK)`;
    4. input after: the recording's SETTINGS record, then END when a stop is pending;
    5. fs's dispatch.
  - **The port's options:** `--record <file>`, only with `--window` and `--ticks`. `--input-script <file>`, only with `--record`. `--unpaced` also goes with `--record`. Anything else is a usage error.
  - **A record run:**
    - is deterministic, and paced unless `--unpaced`;
    - starts os at the host's calendar, which CLOK records;
    - binds os's settings as play does, so the player's values are recorded;
    - has no save store and no cards, until 9f2c;
    - outputs audio at 32029 Hz, as a window replay does.

    The script loads on the main thread after the binds and before the game thread starts, where no pump has run yet. The recording starts in `game_main` before `sl_runtime_start`, with the port's data: a version byte, 1, a byte that says whether a seed was given, and the seed, a u32 little-endian.
  - **The end:** `stop_at_limit` calls `sl_input_record_stop` at the retrace where the tick count reaches `--ticks`. One retrace later it reads `sl_input_record_status`, prints the record line, `ac_port: record …`, and sets the flag the present loop reads. The settings are saved, the window line is printed, and the run exits 0, or 1 when the recording failed.
  - **Every replay,** headless and in a window:
    - binds os's settings, headless too;
    - starts on the main thread after the mount and `sl_input_init`, before `sl_os_start`, so `sl_input_init` moves before `sl_os_start`;
    - starts os at the recording's calendar when it has one, else at 2001-12-14 12:00 as today;
    - takes the seed from the recording's port data when it has some, and `--qrand-seed` with such a recording is a usage error;
    - makes a `--set` of any TICK setting a usage error.
  - **Other window runs stay real time.** Play that isn't recorded gains nothing from determinism, and a paced recording costs 7 or 8 late moves in 20 s (Found by a prototype).
- **Files:**
  - **sonarlib:**
    - `include/sonar/input.h`: the script, `port_data`, `sl_input_record_status`, `sl_input_replay_read_info`, and the replay's start on the main thread;
    - `include/sonar/settings.h`, `os.h`, `runtime.h`: the replay layer, the clock offset at TICK, and the refusal of a script;
    - `src/core/input/input.hpp`, `input.cpp`, `input_api.cpp`: the script, the start block, the SETTINGS record, the stop at a boundary, the status;
    - `src/core/input/profile.hpp`, `profile.cpp`: the most events a device change can send, for the script's check of the queue;
    - `src/core/input/replay.hpp`, `replay.cpp`: version 2 and the info;
    - `src/core/input/script.hpp`, `script.cpp`, new: the script's parser;
    - `src/core/runtime/settings.hpp`, `settings.cpp`, `settings_api.cpp`: the replay layer, and a check of a key and value;
    - `src/core/runtime/toml.hpp`, `toml.cpp`: a value written alone, for a setting's value as text;
    - `src/core/runtime/runtime_api.cpp`: the boundary and the refusal;
    - `src/core/runtime/window.cpp`: no host devices while scripted, and stamps before the start;
    - `src/core/os/time.cpp`, `cpu.hpp`: the clock offset and the start calendar;
    - `src/core/fs/file_system.hpp`, `file_system.cpp`, `mount.hpp`, `package_mount.cpp`: the packages mounted;
    - `src/core/log/log.hpp`, `log_api.cpp`: the program's names from `sl_init_desc`;
    - `src/core/CMakeLists.txt`: the script's parser;
    - `examples/tick30/scene.c`, `tests/synthetic/sweep_tick30_test.cpp`: the record descriptor's new fields, and the recording's hash with the build id left out;
    - `tools/replay/main.cpp`, `script.cpp`, `script.hpp`: `show` and version 2;
    - `tests/unit/core/input_test.cpp`, `settings_test.cpp`, `os_time_test.cpp`, `window_test.cpp`, `record_test.cpp` (new), `tests/unit/tools/replay_test.cpp`, `tests/CMakeLists.txt`;
    - `docs/platform.md`, `docs/validation.md`, `docs/architecture.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/main.c`;
    - `port/tests/title_input.txt`, `port/tests/title_input_set.txt`, `port/tests/record_test.cmake`;
    - `port/CMakeLists.txt`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **Saves in replays,** the memory store seeded from them, the card's busy result and the port's save faults: 9f2c. A record run has no cards until then.
  - **A recording that ends when the window closes,** with no `--ticks`, which a player's recording needs: 9f2c. Until then `--record` needs `--ticks`.
  - **A reset as an input event.** The console's reset button is not an input event yet, and no recording holds one.
  - **The mouse in scripts.** No port reads the mouse as a game's input.
- **Proof:**
  - **`core_input`:**
    - "a script's steps land in their retraces' partitions": adds, presses, releases, moves and removes on a gamepad and a keyboard, in a deterministic run at one retrace a tick and at two, each in its retrace's partition and its tick's, retrace 0 included;
    - "a script refuses what it can't place": each `SL_ERROR_INVALID_ARGUMENT` with its line, `SL_ERROR_BUSY`, `SL_ERROR_NOT_INITIALIZED`, and `SL_ERROR_OUT_OF_MEMORY` with nothing pushed;
    - "version 2's bytes": a recording's start block and SETTINGS records, pinned byte for byte;
    - "version 1 still plays": 9f1's recordings worked by hand replay as before;
    - "a recording's info": `sl_input_replay_read_info` gives back each chunk; an unknown chunk is skipped; a truncated chunk, a known chunk twice and a bad version are refused.
  - **`core_settings`:** "the replay layer": a replayed value wins over an override and a stored value; one for a setting not yet registered is taken at registration; a TICK setting not named holds its default; a change while replaying is stored and not applied; the layer's end applies the targets at the next boundary.
  - **`core_os_time`:** "the clock offset applies at the boundary": set from the main thread mid-tick, it reaches os's time at the next `settings_apply(TICK)`, and `sl_os_set_ticks` still acts at once. "a read-modify-write stores only the field it changes": an override written back as it is in effect stays an override and is not saved, and a change to its field replaces it. "the start calendar": the internal accessor gives the calendar `sl_os_start` resolved.
  - **`core_window`:** "no host devices while a script is loaded": a pumped gamepad and keyboard take no input device; "events before the runtime are stamped 0".
  - **`core_record`,** new, with the runtime, input, settings and os:
    - "a scripted recording replays to the same partitions and settings": a script with presses and a `set` step, recorded, then replayed to the same tick and retrace views at each tick, and the same settings at each boundary;
    - "a set step is seen after its tick's retrace callbacks": a retrace callback of tick n reads the old value, and the code after boundary n the new one;
    - "a stop in a retrace callback keeps that boundary's settings": the SETTINGS record of the last tick is written before END;
    - "the runtime refuses a script": not deterministic, or another video rate;
    - "`sl_input_record_status`": `NOT_FOUND`, `BUSY`, `OK`, and `IO` after a failed write;
    - "a replay holds settings and lets them go": the recorded values hold while the player's change waits, and the player's apply after the end;
    - "a replayed game's system settings change os and store nothing": a game's read-modify-write of os's settings during a replay acts in os at once, and after the end the player's values return unchanged;
    - "a package mismatch is refused": `SL_ERROR_VERSION_MISMATCH` for a package of another tables hash, and a warning for another program.
  - **`tools_replay`:** `show` against a recording worked by hand; `build` writes version 2 with an empty start block.
  - **`ac_port_record`,** new, skipped without the disc or lavapipe, as `ac_port_window_replay` is. It runs offscreen, on the dummy audio driver:
    - `port/tests/title_input.txt` is `0 0 add gamepad`, `1000 0 press start` and `1006 0 release start`. It is recorded under `--window --ticks 1200`, paced, which takes no less than 20 s. `sl-replay show` gives the connection at tick 0, Start down at 1000 and up at 1006, and the calendar, the package and the settings. The recording replays headless, and under `--window --unpaced`, to the record line, apart from its first word.
    - `port/tests/title_input_set.txt` adds `300 set sonar.system.clock_offset=1749600000000`. It is recorded unpaced with `--set sonar.system.progressive_scan=true`. `show` gives progressive scan in SETS and the clock offset in a SETTINGS record at tick 300. Its replays give its record line, which differs from the first recording's.
    - Each of these is a usage error: `--record` without `--window` or without `--ticks`; `--input-script` without `--record`; a replay with `--set sonar.system.progressive_scan=true`; `--qrand-seed` with a recording that carries a seed.
  - **Unchanged:**
    - the port's goldens, its other lines and its other tests, `ac_port_replay` and `ac_port_window_replay` among them;
    - sonarlib's other tests.
  - **The decomp still matches:** `ninja` in the port's clone reaches `build/GAFE01_00/ok`.
- **Gates:** sonarlib's dev, ci-clang and clang-format; tsan on `core_input`, `core_record`, `core_window` and `core_runtime`; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged; the decomp matching.
- **Docs:**
  - **input.h:** the script; `port_data`; the stop at a boundary and `sl_input_record_status`; `sl_input_replay_read_info`; the replay's start on the main thread, its check of the packages and its settings.
  - **settings.h:** the replay layer. **os.h:** the clock offset at a tick; only changed fields stored, and nothing during a replay. **runtime.h:** the refusal of a script.
  - **replay.hpp:** version 2's format, and settings in it.
  - **platform.md:**
    - the input recording bullet: the start block and settings with their tick;
    - Replay scripts: version 2, `sl-replay show`, and the device script beside `sl-replay`'s;
    - the last paragraph of Replay scripts: recording in 9f2b, saves in 9f2c;
    - the events paragraph: a window's events before the runtime runs are stamped 0.
  - **validation.md:** replays carry their start and settings.
  - **architecture.md:** `sl-replay show` among the tools.
  - **The port's NOTES.md:** `--record`, `--input-script`, a record run's start, every replay's start, and the record test.
  - **The port's README.md:** the usage line.
  - **roadmap.md:** row 9f2b done; "Steps 2a to 7h, 9a, 9b, 9f0, 9f1, 9f2a, 9f2b and 11a to 11d are specified".

#### Step 9f2c: saves in replays

- **Does:** a window run saves to the player's cards while it records, and its recording replays on a memory store that starts from the saves the record run started from, never the player's. Four changes in sonarlib and four in the port:
  1. **Recordings that carry the saves.** A recording holds every save of the store the port gives it, as the store held them at the start. A replay seeds a memory store from them.
  2. **The card's busy result as a dispatch point.** In deterministic mode a card call on a game thread that finds its slot busy first delivers os's pending interrupts, as normal mode delivered them at the raise. A game that spins on the card's result no longer hangs.
  3. **A device script's close.** A script step closes the window as a player's close does, so that a test ends a recording the way a player does.
  4. **`sl-replay show`** prints the saves.
  5. **The port's cards in record runs and replays.** A record run saves to the player's cards. A replay of a recording that carries saves has the recorded cards on a memory store.
  6. **A recording that ends when the window closes,** with no `--ticks`, and `--date`, a record run's start calendar.
  7. **The port's two save faults,** each a Portability edit: `famicom.arc`'s icon headers, which crash every town save, and the palettes copied past their ends, which put a host pointer in the town file.
  8. **The port's saves line,** which names the store's saves by a hash, and the save test.
- **Why:**
  - **A replay has no cards.** Headless runs, window replays and record runs have no save store (`main.c`). A game played with a card cannot be recorded, and a recording of a game that saved replays without the save.
  - **A recording misses the saves it started from.** 9f2b's start block holds the program, the packages, the calendar, the settings and the port's data. A recording made over a saved town replays from a blank card.
  - **The player's saves must stay the player's.** platform.md's Saves says replays and tests use an in-memory store that starts from the save recorded with the replay.
  - **A player's recording has no tick count.** `--record` needs `--ticks`, and a window closed first exits 1 with a recording that has no end.
- **Found by a prototype** (9f2's survey, never committed). The port gained `--card-dir`, a headless save store with `card-a` in slot A, and replays ran on it. Every run was headless, at 2001-12-14 12:00.
  - **The card's wait hangs.** A headless run with a card hangs after the title's Start, in `mCD_LoadLand`'s `while (res == mCD_RESULT_BUSY) res = mCD_get_space_bg(...)` (`m_card.c:3853-3856`). The loop polls `CARDGetResultCode` after `CARDMountAsync` and never reaches an os call. The prototype's `CARDGetResultCode` dispatched os's pending interrupts on a busy result, as the DSP's glue does for its mailboxes (`dolphin_dsp.c:144-146`), and the run went on.
  - **A card changes the start.** With `card-a` in slot A there is no scene 28, the no-card prompt: scene 19 comes at 1060, so the town replay's lines from scene 19 on move by -1418 ticks.
  - **A new town's save** (`specs/9f2/c3.txt`, 38400 ticks): Start at 1000, the train at 4780, the two keyboards at 7682 and 9382, the station at 15775, Nook's house at 22710, Nook's talk outside to 33141, one villager's talk, which the gyroid needs before it saves a town never saved (`ac_haniwa_move.c_inc:157-185`), then the gyroid's Save at 36106. Scene 34, the save, at 37011; `card create 0 DobutsunomoriP_MURA_d 466944` at 37856, 57 writes of 8192 bytes, the rename at 38003, the title at 38332. Two runs gave the same line, about 18 s each.
  - **The town loads.** A 3400-tick script on a copy of the card, Start at 1000 and A every 80 from 1100, reached the Chief's talk at 1062 and the town, scene 7, at 3162. The game writes the town file on load: 8 writes of 8192 bytes at 2652 to 2700. Two runs gave the same line and the same card files, about 1.2 s each.
  - **The save crashes** without a fix of `famicom.arc`'s icon. `mCD_SaveHome_bg` calls `mCD_create_famicom_file` after the town file is written (`m_card.c:3695`, `3721`), which reaches `SetupInternalCommentImage` (`famicom.cpp:711`). It reads `famikon.bti.szs`'s `ResTIMG` header, still in the console's byte order, so `SetupResIcon` takes a 32×32 image for one of 0x2000 by 0x2000 and copies 64 MiB from past its buffer: SIGSEGV. The prototype swapped the header's fields after `getGlbResource`, and the save finished.
  - **The town file differs between runs.** At its data's offsets 0xDF0 and 0x1330 each run's file holds an 8-byte host pointer, a different one each run, then 0xAB fill, in the 0x200 bytes copied as the banner's palette and the icon's. The load reads none of it, so the load stays deterministic.
- **Read in source:**
  - **The start block** (`replay.hpp:29-41`, `replay.cpp:242-245`): a reader skips a chunk it doesn't know; a known chunk twice, or with bytes left over, is invalid. `input_api.cpp:175-184` builds the block in memory, and the writer writes it in pieces of at most 4096 bytes.
  - **The save store** (`save_store.cpp`): `SL_SAVE_STORE_MEMORY` stores behave as disk stores do, backups included. `sl_save_list` gives the names in byte order. `sl_save_export` gives the newest good copy's container bytes as they are. `sl_save_import` checks the bytes and commits them unchanged, keeping their sequence; a later write takes the next. A container holds its sequence and its `sonar.meta` time.
  - **The card kit** (`kits/card`): a card is a header save, `"<card>"`, and a save a file, `"<card>-fNNN"`. A file's save time is the card's virtual clock's (`card_store.cpp:128`), so a replay at the recorded calendar writes the same containers. `kit.card.slot_a` and `slot_b` are TICK settings, so a recording holds them. A call given a callback does its work, sets the slot busy and raises the kit's interrupt, which a deterministic run delivers only at `sl_os_irq_dispatch` (`memcard.cpp:359-383`, `cpu.cpp:30-34`). Until then `sl_memcard_get_result` and every other call on the slot return `SL_MEMCARD_BUSY`. In normal mode the raise delivers at once on a game thread, so no call sees the slot busy unless interrupts are disabled.
  - **`sl_os_irq_dispatch`** from a game thread holding the token delivers what is pending without moving time. With interrupts disabled it returns `SL_ERROR_BUSY` and delivers nothing. From a thread that is not a game thread it waits for os to be idle.
  - **The palette copy** (`m_card_bti.c_inc:31-32`): `mCD_set_bti_data` copies `pal_size` bytes from a `.bti`'s palette, and every caller passes 0x200: the town's banner and icon (`m_card.c:3204-3205`, `3467-3468`), the passport's (`4912`, `4922`, `6933`, `6945`) and the gift letters' (`2900`). The `.bti` is in a buffer of its size rounded up to 32, so a shorter palette is followed by the next heap block's header, which holds a host pointer. On the console the same bytes were a 32-bit header at fixed addresses, never drawn. The gift letter's checksum covers the icon's palette (`m_card.c:2901-2902`), so the bytes must be fixed where they are copied, not masked in the save's views.
  - **`famicom.arc`** (`famicom.cpp`): its `.bti.szs` members are expanded by `JKRCompArchive::fetchResource` into a fresh buffer at each fetch, which each site removes after use. Three sites read a `ResTIMG` from them: `famikon.bti.szs` in `SetupInternalCommentImage`, on every town save, and `newdisk_system.bti.szs` and `newdisk.bti.szs` in `SetupExternCommentImage`, reached only through the emulator, which declines to start on the port (`famicom.cpp:1648-1651`). The importer leaves the archive's members as they are: converting their headers would mean expanding Yaz0 and laying the archive out anew, against the rule that a converted archive keeps every offset (`port/importer/archive.hpp:1-4`).
  - **The port** (`main.c`): `start_saves` opens the player's store on `user:saves` with two backups for `ac_card_set_store`, which `CARDInit` gives the kit. A replay and a record run skip it and the cards' settings bind. `stop_at_limit` stops a recording at `--ticks`'s retrace and prints the record line one retrace later. The present loop breaks at a close, and a record run's close before its end exits 1.
  - **Sticks in a device script** (`profile.cpp`, `bindings.cpp`): the GameCube profile's main stick takes `left-x` and `left-y` through a radial deadzone of 0.08 and a saturation of 0.95, Y flipped, to a radius of about 100.8 counts. `axis left-x 30902` gives `stick-x=100` and `axis left-y 30902` gives `stick-y=-100`, each within a window of about 280 values, and 0 inside the deadzone. A diagonal's two values come from the same radial math. `south` is A. So each line of a replay script has a device script's equal.
- **Settled here:**
  - **The saves in a recording:**
    - `sl_input_record_desc` gains `sl_save_store saves`, zero for none, so input.h includes fs.h.
    - With a store, `sl_input_record_start` writes a start chunk `SAVE`: a varint count, then each save's name and its container bytes, each as a string is, in `sl_save_list`'s order, each from `sl_save_export`. An empty store gives a count of 0. Without a store there is no `SAVE` chunk. A failed list or export fails the start, with nothing written.
    - The version stays 2. A reader before 9f2c skips `SAVE`; none was released.
  - **The saves in a replay:**
    - `sl_input_replay_info` gains `has_saves` and `save_count`.
    - New `sl_input_replay_import_saves(data, size, store)`, any thread, imports each save the recording carries into `store` with `sl_save_import`. It returns `SL_ERROR_NOT_FOUND` for a recording with no `SAVE` chunk, `SL_ERROR_INVALID_ARGUMENT` for bytes that aren't a recording, and the store's error for a save it refuses, after the saves before it. The store a replay seeds is a memory store, so the player's saves are never read or changed; the port opens it.
  - **The card's busy result** (`kits/card`): every call on a slot, `sl_memcard_get_result` included, first checks whether the slot is busy. If it is, and the call is on a game thread (`sl_os_thread_current().id != 0`), in deterministic mode, outside interrupt context, it releases the kit's lock, calls `sl_os_irq_dispatch` once, and then does what it does. The pending completion's callback has then run, as it would have at the raise in normal mode, and the call sees what normal mode shows. With interrupts disabled the slot stays busy, as on the console. Normal mode is unchanged.
  - **The device script's `close`:** `<retrace> close`. At the boundary of tick r, on the game side, as a `set` step is made, it requests the platform's quit; the window system's next pump takes it as a quit event, so `sl_window_quit_requested` returns nonzero on the main thread. Without a window system it does nothing. It is not a device step, so the queue check leaves it out.
  - **`sl-replay show`** prints `saves <n>`, then `save <name> <size> hash <hash>` for each, the hash `sl_hash64` of its container bytes in 16 hex digits.
  - **The port's record run:**
    - opens the player's store as play does, binds the cards' settings as play does, so the slots and the player's changes to them are recorded, and gives the store to `sl_input_record_start`;
    - with `--input-script` starts input with an `event_capacity` of 65536 (settled in the build: a script's device steps are all queued at its load, and the save script's need more than the default 4096);
    - with `--ticks` ends at the limit as in 9f2b;
    - without `--ticks` ends when the window closes. Any close of a record run ends it the same way: the present loop sets a flag and goes on presenting; `stop_at_limit` reads it at the next retrace, stops the recording, and one retrace later prints the record line and ends the run, which exits 0, or 1 when the recording failed. When the recording has not ended 5 s after the close, the run prints `ac_port: <file>: the recording did not end after the window closed` and exits 1;
    - takes `--date <YYYY-MM-DD>T<HH:MM:SS>`, which starts the console's clock at that local date and time instead of the host's, as CLOK then records. `--date` without `--record`, or a date that isn't one or is before 2000, is a usage error.
  - **The port's replays,** headless and in a window: a recording with a `SAVE` chunk, even one of no saves, gets a memory store (`SL_SAVE_STORE_MEMORY`, two backups) seeded by `sl_input_replay_import_saves` before `CARDInit`, given to `ac_card_set_store`, and the cards' settings bound, so the recorded slots apply through the replay layer (settled in the build: they are bound before `sl_input_replay_start`, which puts the recorded values in effect at once, as os's). A recording without saves has no store and no cards, as in 9f2b: the town replay, the title replay and their goldens are unchanged.
  - **The saves line:** a record run and a replay with a store print `ac_port: saves <n> hash <hash>` after their record or replay line: the store's save count, and `sl_hash64` over each save's name, with its terminating zero, and its `sl_save_export` bytes, in `sl_save_list`'s order, each seeded with the hash before, in 16 hex digits. A record run's and its replay's are the same when their cards end the same, byte for byte, sequences and save times included (settled in the build: the port lists the names first and then exports each, as `sl_save_list`'s callback must not call into the store).
  - **The tick grid** (settled in the build): `TickClock::set_rate` at the rate the clock already runs at changes nothing. AC sets 1 retrace per tick again at tick 490 (`JFWDisplay.h:169`), and the segment that call started began at tick 490's rounded time, so after it the deadline of every third tick fell a nanosecond short of the exact grid, and a device script's step at that retrace reached the game a tick late.
  - **The edits** (NOTES.md's edits list, Portability):
    - **`famicom.cpp`:** under `SONAR_PORT`, the `ResTIMG` header each of the three sites fetches is converted to the host's byte order in place by one function, right after `getGlbResource`. Each fetch is a fresh copy, so no header is converted twice. NOTES.md's `famicom.arc` paragraph, which says nothing reads the images, says which do.
    - **`m_card_bti.c_inc`:** under `SONAR_PORT`, `mCD_set_bti_data` copies the palette's own bytes, its entry count times two, at most `pal_size`, and zeroes the rest of `pal_size`, as the game's own `SetupResIcon` does for the Famicom's icon (`famicom.cpp:1896-1899`). What the console's bytes past the palette were is not reproduced.
- **Files:**
  - **sonarlib:**
    - `include/sonar/input.h`: `saves`, the `SAVE` chunk, `has_saves`, `save_count`, `sl_input_replay_import_saves`, the `close` step;
    - `src/core/input/input.hpp`, `input.cpp`, `input_api.cpp`: the chunk, the import, the close step;
    - `src/core/input/replay.hpp`, `replay.cpp`: the chunk's id and reading;
    - `src/core/input/script.hpp`, `script.cpp`: the `close` step;
    - `src/core/runtime/window.cpp`: the script's close as a quit;
    - `src/core/runtime/tick_clock.hpp`, `tick_clock.cpp`: the same rate set again (settled in the build);
    - `kits/card/include/sonar/card/memcard.h`, `kits/card/src/memcard.cpp`: the busy result as a dispatch point;
    - `tools/replay/script.cpp`: `show`'s saves;
    - `tests/unit/core/input_test.cpp`, `record_test.cpp`, `window_test.cpp`, `tick_clock_test.cpp`, `kits/card/tests/memcard_test.cpp`, `tests/unit/tools/replay_test.cpp`;
    - `docs/platform.md`, `docs/validation.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/main.c`;
    - `src/static/Famicom/famicom.cpp`, `src/game/m_card_bti.c_inc`;
    - `port/tests/save_input.txt`, `port/tests/load_input.txt`, `port/tests/save_test.cmake`, all new, and `port/tests/record_test.cmake`;
    - `port/tests/card_port_test.c` (settled in the build);
    - `port/CMakeLists.txt`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **Other files a game keeps.** Only the save store's saves are recorded; the settings file and the pipeline cache are not save data.
  - **A replay's cards written out.** A replay's memory store ends with the run. The saves line names its cards, and nothing exports them.
  - **The other two Famicom icons proved.** Their sites are converted with `famikon`'s, but only the emulator reaches them, and it doesn't start on the port.
  - **A reset as an input event,** and the mouse in scripts, as in 9f2b.
- **Proof:**
  - **`core_input`:**
    - "the saves chunk's bytes": a recording of a memory store with two saves, its `SAVE` chunk pinned byte for byte; `sl_input_replay_read_info` gives `has_saves` and the count, and neither without a store;
    - "a recording's saves import": `sl_input_replay_import_saves` into an empty memory store gives back each save, its `sl_save_export` bytes the same; `SL_ERROR_NOT_FOUND` without the chunk; a truncated chunk refused;
    - "a script's close": `<retrace> close` parsed, and refused with anything after it.
  - **`core_record`:** "a recording carries the saves it started from": a save written to the store after the start is not in the recording, and the replay's import gives the store as it was at the start.
  - **`core_window`:** "a script's close is a quit": in a deterministic run with a window system and a script ending `r close`, `sl_window_quit_requested` is 0 before tick r's boundary and nonzero after the pump that follows it.
  - **`kit_card`** (`memcard_test.cpp`): "a busy result delivers on a game thread": in deterministic mode a game thread's `sl_memcard_get_result` after an async mount runs the callback and returns its result, and a second call on the slot proceeds; with interrupts disabled it stays busy; off a game thread it stays busy until `sl_os_irq_dispatch`. The cases that expect busy before a dispatch are restated for a thread that isn't a game thread.
  - **`tools_replay`:** `show` of a recording with saves.
  - **`ac_port_save`,** new, skipped without the disc or lavapipe, offscreen on the dummy audio driver. `port/tests/save_input.txt` is the prototype's save script in device steps, `press a 6` as a press of `south` and its release six retraces later and each move as the axes' values above, ending `38400 close`. `port/tests/load_input.txt` is the load script, ending `3400 close` (settled in the build: the save script talks to the villager at 34280, beside the player, and drops the prototype's A at 35620, which began a second talk, as the card's busy result now delivers at the call and the villagers wander as they did not in the prototype; its scenes are the prototype's, 34 at 37011 and the title at 38332):
    - **The save:** `save_input.txt` is recorded under `--window --unpaced --date 2001-12-14T12:00:00`, on an empty user directory. The run exits 0 and prints the play line, the record line, the saves line with 2 saves, and the window line with `card-a` in slot A. `sl-replay show` gives `saves 0`.
    - **The faults:** `sl-card extract` of the town file gives zeros at its data's 0xDE0 to 0xE40 and 0x1320 to 0x1440, past the winter banner's 208 entries and the icon's 112.
    - **The load:** `load_input.txt` is recorded the same way on the same directory. Its record line ends at scene 7, the town, and its saves line differs from the save's. `show` gives `saves 2`, with `card-a` and `card-a-f000`.
    - **The replays:** each recording replays headless to its record line and its saves line, named replay. The load's replays again in a window, `--unpaced`, on a user directory of its own, to the same lines, and that directory has no saves afterward.
    - **The player's cards are the player's:** the save directory's files are byte for byte the same before the replays and after.
    - **Usage errors:** `--date` without `--record`, and `--date 1999-12-31T00:00:00`, each exit 2.
  - **`ac_port_record`:** its record runs and replays now have `card-a`, so its window lines name it; the first recording's `show` gives `saves 0`, the second's `saves 1`; `--record` without `--ticks` is no longer a usage error, and leaves the list.
  - **`ac_card_port`** (settled in the build): its test runs the adapter on a game thread in deterministic mode, so the cases that expected a busy result before a dispatch now hold interrupts disabled around them, as `kit_card`'s are restated for a thread that isn't a game thread. A poll of the async write and of the format, with no callback, and of a new async read with one, gives the result at the call, the read's callback run once in interrupt context, as `mCD_LoadLand`'s loop now sees.
  - **Unchanged:**
    - the port's goldens, `ac_port_replay`, `ac_port_window_replay` and its other tests;
    - sonarlib's other tests.
  - **The decomp still matches:** `ninja` in the port's clone reaches `build/GAFE01_00/ok`.
- **Gates:** sonarlib's dev, ci-clang and clang-format; tsan on `core_input`, `core_record`, `core_window` and `kit_card`; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged; the decomp matching.
- **Docs:**
  - **input.h:** the saves in a recording and their import; the `close` step. **memcard.h:** the busy result as a dispatch point.
  - **platform.md:**
    - Saves, deterministic mode: the store a replay seeds from its recording;
    - Spin loops: a kit whose result a game polls makes the poll a dispatch point, as the card kit does;
    - Device scripts: the `close` step;
    - `sl-replay show`'s saves, and the last paragraph of Replay scripts: saves in replays from 9f2c.
  - **validation.md:** replays carry their saves.
  - **The port's NOTES.md:** a record run's cards, its end at the close and `--date`; a replay's memory store; the saves line; the two edits; `famicom.arc`'s paragraph; the save test.
  - **The port's README.md:** `--record` without `--ticks`, `--date`, and the replays' cards.
  - **roadmap.md:** row 9f2c done.

#### Step 9f3a: interpolation off

- **Does:** `sonar.video.interpolation`, a library setting, on by default. A player turns it off to see the console's frames as they were shown, or to make a weaker host do less. With it off, a window presents each frame once, at alpha 1, when the frame arrives, and nothing between. Four changes in sonarlib and two in the port:
  1. **The setting,** registered with the window's other video settings, and so shown on the overlay's Settings page.
  2. **A window's frames with the setting off.** `sl_window_frame_begin` waits for a frame newer than the last one presented, and `sl_window_alpha` gives a port the alpha to present at.
  3. **The loop with the setting off.** `sl_runtime_run`'s window loop presents once after each tick at alpha 1, as its zero `present_rate` does.
  4. **The overlay while it is open.** The window presents at its pacing, so the overlay stays responsive and the game's frame shows under it at alpha 1.
  5. **The port's alpha,** from `sl_window_alpha`.
  6. **The port's window line,** which counts the presents blended.
- **Why:**
  - **The mode table already has Off.** time-and-interpolation.md's presenter table lists Off as "the latest frame, presented when it arrives", but no setting or call gives it to a window. The loop has it only through a zero `present_rate`, which cannot be combined with a window (`runtime_api.cpp:565-570`). A port in game-thread mode computes its own alpha, as Animal Crossing's does (`main.c:904`), so it has no way to turn interpolation off.
  - **Every enhancement gets an off switch.** Interpolation is on in every window, so every player sees it, and it has no switch.
  - **9f3b needs it.** Its hashes are proved the same with interpolation off, through the setting.
- **Read in source:**
  - **The video settings** (`window.cpp:68-72`, `105-152`, `736-762`): `register_video_settings` registers `sonar.video.mode`, `pacing` and `frame_limit`, each only when `sl_settings_find` misses it, all `SL_SETTING_APPLY_FRAME`. `settings_bind` installs `video_watch`, whose `video_changed` applies each by its key. A bool setting is registered as os's `register_bool` registers one (`os/time.cpp:157-167`), with `SL_SETTING_BOOL` and `default_int`, there at `SL_SETTING_APPLY_TICK`.
  - **`sl_window_frame_begin`** (`window.cpp:825-834`): applies every pending frame setting, waits for the pacer's limiter, and returns the time on the runtime's clock (`runtime.cpp:549-554`). It never waits for a tick or a frame. FIFO's wait is in the present (`window.cpp:841`).
  - **The present target** (`pacer.hpp:27-36`): a window presents through a `PresentTarget`, its software surface or the GPU sink's swapchain (`window.hpp:119-138`, `swapchain_target.hpp:59`). The window system knows nothing of frames.
  - **Frames** (`renderer.cpp:776`, `1302-1335`): a frame gets its serial at `sl_frame_begin`, counting from 1, and `frames_submitted` counts its submit. `sl_render_present` blends the two latest submitted frames and holds the latest at alpha 1 once a tick has begun since its submit (`resolve.cpp:426-449`). `sl_resolved_frame.serial` names the frame it resolved.
  - **The loop** (`runtime_api.cpp:311-374`): with a zero `present_rate` the loop presents once after each tick, at alpha 1 (`361-366`). With a window it begins due ticks, then waits in `sl_window_frame_begin`, begins the ticks due by then and presents at the clock's alpha (`311-340`), so images follow the pacing, not the ticks.
  - **The overlay** (`settings_page.cpp:42-47`, `138-203`): the Settings page lists every `sonar.*` setting that is not hidden, grouped by its key's second part, and a bool as a checkbox; it rebuilds when the settings' count changes. The overlay draws only inside a window's present (`swapchain_target.cpp:143-171`). The window system reaches it through the event route `sl_ui_init` installs (`window.hpp:43-47`).
  - **The port** (`main.c:862-920`): the main loop pumps, calls `sl_window_frame_begin`, presents the latest frame at `sl_clock_alpha` of its time with the overlay over it, and counts the window's presents in the window line's `frames`.
- **Settled here:**
  - **The setting:** `sonar.video.interpolation`, bool, default on, `SL_SETTING_APPLY_FRAME`, labelled "Frame interpolation" with the help "Blends the game's last two frames at each present; off shows each frame once, as the game drew it", registered by `sl_window_settings_bind` with the other three and only when `sl_settings_find` misses it. It changes what is shown, never what is simulated, so it is not a TICK setting: a recording neither holds it nor replays it, and `--set` may give it in a replay. It applies to the bound window; a window that is not bound interpolates.
  - **Each frame, not each tick's.** The row before this step's split said each tick's frame. A tick that submits no frame, as in a load, has none to present, and the window presents the held one again; of two frames submitted in one tick, the window presents the latest, as the mode table's Off says.
  - **`float sl_window_alpha(sl_window window, uint64_t present_ns)`,** main thread: `sl_clock_alpha(present_ns)` while the window interpolates, and 1 while it is bound with the setting off, from the `sl_window_frame_begin` that applied the change. 1 for a stale window.
  - **A window's frames with the setting off.** For the bound window, after the limiter's wait, `sl_window_frame_begin` waits until a frame newer than the last one `sl_render_present` resolved has been submitted, then returns its time as before (settled in the build: before the limiter's wait instead, so the frame's record starts after the limiter as every record does, its CPU time leaves the wait for the frame out, and the frame takes the limiter's first slot after it arrives). The wait ends sooner in three cases, so the window keeps pumping:
    - a tick ends with no frame submitted in it, as in a load or a stall: the window presents the held frame again, once for each such tick. A bound on the host clock instead would end a wait that a frame late in its tick would have ended a moment after, and present the held frame between two frames;
    - the runtime is paused, stopped or not running: no wait;
    - the overlay is visible: no wait, so the overlay draws at the window's pacing.

    (Settled in the build: there is no wait on the runtime's tick thread either, which would wait for itself, and none longer than 100 ms on the host clock, so the window still pumps when no tick ends, as when the tick thread waits on the main thread. The bound is three ticks at 30 Hz, so it ends none of the waits the first case means. A pause or a stop that begins during a wait ends it within 5 ms. The ticks without a frame are spent at each `sl_window_frame_begin`, waiting or not, so one that ended while the window interpolated or showed the overlay ends no later wait.)
  - **How the window knows of frames.** The render module tells the window system the serial of each frame submitted, from `Renderer::submit`, and of each frame resolved, from `sl_render_present`, and at each tick boundary whether the tick that ended submitted a frame, as the runtime tells the render module of each tick boundary (`render_api.cpp:75`). The window system keeps the serials and a count of the ticks that ended without a frame, and a waiting `sl_window_frame_begin` wakes at a submit and at such a tick's end. A frame submitted after `sl_window_frame_begin` returns and before `sl_render_present` is the one resolved, so it is neither shown twice nor waited for again. With no render module running there are no frames, and `sl_window_frame_begin` waits for none.
  - **The overlay hook.** The event route gains `visible`, nonzero while the overlay is shown, which `sl_ui_init` installs with the others.
  - **The loop.** With its window bound and the setting off, `sl_runtime_run`'s window loop presents once after each tick at alpha 1. The loop's thread is the tick thread, so it never waits for a frame there: after the tick callback, it calls `sl_window_frame_begin` without the wait for a frame, then the present callback and `sl_window_present`. While the overlay is visible it presents at the pacing, at alpha 1. With the setting on it is unchanged. (Settled in the build: `sl_window_frame_begin` itself, which waits for no frame on the tick thread. The loop waits for a tick at most one retrace at a time, so a change of the setting or the overlay shown takes effect while no tick begins. Paused, it presents at the pacing, at alpha 1, as with the overlay.)
  - **The port:**
    - the main loop's alpha is `sl_window_alpha(shown, now)`, for a stale window 1 as before;
    - the window line gains `blended <n>` after `frames <n>`: the presents at an alpha below 1.
- **Files:**
  - **sonarlib:**
    - `include/sonar/window.h`: `sl_window_alpha`, the setting in `sl_window_settings_bind`'s list, and `sl_window_frame_begin`'s wait;
    - `src/core/runtime/window.hpp`, `window.cpp`, `window_api.cpp`: the setting, the latest serial and the wait, `sl_window_alpha`, the route's `visible`;
    - `src/core/runtime/runtime_api.cpp`: the window loop;
    - `src/core/render/renderer.cpp`, `resolve.cpp`, `render_api.cpp`: each submit's and each resolve's serial, and each tick's end without a frame, to the window system;
    - `src/core/ui/` (the event route's install): `visible`;
    - `tests/unit/core/window_test.cpp`, `tests/gpu/window_test.cpp`;
    - `docs/time-and-interpolation.md`, `docs/platform.md`, `docs/validation.md`, `docs/roadmap.md`.
    - (settled in the build: also `src/core/runtime/runtime.hpp`, for the tick thread's check; `src/core/render/render.hpp`, for the latest frame's tick; and `include/sonar/runtime.h`, for the loop.)
  - **The port:**
    - `port/adapter/main.c`;
    - `port/tests/window_test.cmake`, `port/tests/window_replay_test.cmake`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **A port's own default.** time-and-interpolation.md says each port chooses its default mode. The default is on for every port until one asks for another.
  - **Measured runs.** `sl_measure`'s zero `present_rate` already presents each frame once at alpha 1. A measured run's rate is its own, not the player's setting.
  - **Switches for parts of the blend.** The setting turns the presenter's whole blend off. A switch for one view, layer or object is not in this step.
  - **Repeating a frame for the display's refreshes.** With the setting off, a window presents each frame once. A display faster than the game shows each image until the next, as the console's did.
- **Proof:**
  - **`core_window`:**
    - "the interpolation setting": `sl_window_settings_bind` registers `sonar.video.interpolation`, bool, default on, `SL_SETTING_APPLY_FRAME`, not hidden. `sl_window_alpha` gives `sl_clock_alpha`'s value while it is on, and 1 from the `sl_window_frame_begin` after it is set off. It gives 1 for a stale window, and the clock's value for a window that is not bound, whatever the setting;
    - "interpolation off without frames": with no render module and the setting off, `sl_window_frame_begin` waits for nothing more than the pacing;
    - "interpolation off waits for each frame": on the null sink, with a virtual window bound and the setting off, in real time, a game thread at 30 Hz submits a frame in each of 30 ticks and then none for 5. The main loop pumps, calls `sl_window_frame_begin`, `sl_render_present` at `sl_window_alpha` and `sl_window_present`:
      - each submitted frame is resolved once, in order, at alpha 1, its `sl_resolved_frame.serial` one past the last;
      - in the 5 ticks without a frame, the held frame is presented again once for each that has ended;
      - with the overlay shown (`sl_ui_show`), `sl_window_frame_begin` returns at the pacing without a new frame, and after `sl_ui_hide` it waits again;
    - "a window's loop with interpolation off": `sl_runtime_run` with the bound window and the setting off presents once after each tick at alpha 1, and every frame record's alpha is 1; set on during the run, it presents at the pacing again from the next frame.
  - **`gpu_window`** (`tests/gpu/window_test.cpp`): "interpolation off presents each frame as it was rendered": the same run on a virtual window on the GPU sink, each frame its own image. The pixels read after each present are byte for byte those of the same frame in a reference pass that presents each frame at alpha 1 right after its submit, as validation.md's requirement 2 asks.
  - **`ac_port_window_replay`:** the title replay runs again in a window, paced, with `--set sonar.video.interpolation=false`. It must exit 0 with the headless run's replay line, in scene 28, and its window line `blended 0`. The paced title run with the setting on must give `blended` above 0. The settings file afterward holds no `interpolation`, as the `--set` lasted for its run. The run adds about 20 seconds to the test.
  - **`ac_port_window`:** its window line pattern takes `blended`.
  - **Unchanged:** sonarlib's other tests, `sweep_scene` and `sweep_tick30` included; the port's goldens and its other tests.
- **Gates:** sonarlib's dev, gpu, ci-clang and clang-format; tsan on `core_window`; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged.
- **Docs:**
  - **window.h:** `sl_window_alpha`, the setting, `sl_window_frame_begin`'s wait.
  - **time-and-interpolation.md:** the presenter's Off mode through the setting; `sl_window_frame_begin`'s wait; the loop with a window and the setting off; the overlay while open.
  - **platform.md:** the settings table's row for `sonar.video.interpolation`.
  - **validation.md:** the sweep's "with interpolation off" through the setting on a port.
  - **The port's NOTES.md:** the window's alpha, `blended` in the window line, the new run of the window replay test. **README.md:** the setting among the player's.
  - **roadmap.md:** row 9f3a done.

#### Step 9f3b: state hashes and dumps

- **Does:** a hash of the game's state at each tick boundary, of the structures a port registers, and the port's use of it and of state dumps. The frame-rate sweep's requirement 1 is then checked on a port at every tick, and a divergence is found at its tick and named by its variable. Three changes in sonarlib and five in the port, and five more its build found (below, Found in the build):
  1. **`sl_state_add`,** which registers a structure, as its bytes or through a function of the port's that leaves its pointers out.
  2. **The hash at each tick boundary** of everything registered, given to a listener, while no game thread runs, right after a requested dump is written.
  3. **`sl_state_hash`,** the latest boundary's hash.
  4. **The port's registrations:** `common_data` without its pointers, the random numbers' state, the game's frame counters and play's actors.
  5. **`--state-hashes <file>`,** a line for each tick boundary with its hash.
  6. **`--dump <dir> --dump-tick <n>` and a symbol manifest beside `ac_port`,** as the tick30 example has them.
  7. **`--plant <n>`,** which changes one byte of the save at tick n, for the test.
  8. **`--measure` with `--replay`.**
  9. **Game threads' stacks in dumps,** in sonarlib, so a pointer into one compares by thread and offset, as a pointer into main memory compares by arena and offset.
  10. **The empty ports' pads and JUTConsole's list,** two edits on the port's path.
  11. **The host's padding in the dolphin_os kit's queues and mutexes,** which their init now clears, in sonarlib.
  12. **Manifest patterns that name a file,** in sonarlib, so a port leaves out its adapter's file-local variables and not the game's of the same name.
- **Why:**
  - **Requirement 1 at every tick.** validation.md asks that game state hashes per tick, or state dumps, match at every rate. A port checks it today by the `measured` line, the same at each rate (validation.md, the port's sweep, item 1). That line's `hash` is `sl_render_frame_hash` (`emu64_glue.c:378-408`): it hashes the last frame drawn, not the game's state, and says nothing of the ticks before. No state hash exists.
  - **The replay hash matrix and the dumps start from a hash per tick.** validation.md's Native determinism has each host write "a hash of the game's state per tick", and when hashes differ, "both runs dump the first differing tick". Dumps exist (dump.h, D31), but only the tick30 example uses them (`dump_tick30`). The port has no symbol manifest and cannot request a dump.
  - **A measured run plays only the title demo.** `--measure` is refused with `--replay` (`main.c:1022`), so the sweep's rates see no input but the demo's.
- **Read in source:**
  - **The tick boundary** (`runtime_api.cpp:166-175`):
    - `run_tick_boundary` writes a requested dump first, with `dump_tick_boundary(tick.index)`, so the dump holds the state the game left at the end of the tick before. The render boundary, input's and the TICK settings follow.
    - No game thread runs meanwhile. In deterministic mode the runtime's own thread runs it, holding the CPU while the tick thread waits in os (`runtime.h:17-26`, `runtime_api.cpp:196-212`). Otherwise the tick thread runs it holding its token.
    - The fixed point's hook, which runs the retrace callbacks, comes before it (`runtime.cpp:235-239`).
  - **Dumps** (`dump.h`, `dump_api.cpp:38`, platform.md's State dumps):
    - `sl_dump_request` writes at the boundary that begins its tick, to a virtual path.
    - The tick30 example mounts its `--dump` directory writable as `dumps:` and writes `dumps:tick30.sldump` (`examples/tick30/scene.c:342-346`).
    - `dump_tick30` compares two dumps with `sl-dump-compare --symbols <exe>.slsym` and matches `first difference: tick30_jumps at +0x0 of 4 bytes` (`tests/synthetic/dump_tick30.cmake:25-41`).
    - `sonar_add_symbol_manifest` writes the manifest beside the executable (`cmake/SonarTools.cmake:9-30`). A port narrows the variables compared with patterns, and leaves out those that hold pointers into the stack or the host heap, which compare by value.
  - **Hashing** (`src/base/include/sonar/base/hash.h:24-31`): `sl_hash64`, and the streaming `sl_hash_state` with `sl_hash_reset`, `sl_hash_update` and `sl_hash_digest`. It is XXH3, which gives the same value on every host, and a digest equals `sl_hash64` of the same bytes and seed.
  - **The game's state:**
    - **`common_data`** (`m_common_data.c:5`, `m_common_data.h:190-332`) is 0x2DC00 bytes on the console. Its first 0x26000 bytes are `Save save`, the bytes written to the card, with no pointers. Its fields that are or hold pointers are `clip` (`Clip_c`, which holds only pointers, line 197), `now_private` and `now_home` (199-200), `npc_schedule` (232; each `mNPS_schedule_c` holds an `id` and a `data_table` pointer, `m_npc_schedule_h.h:34-35`), `start_demo_request` (241; `mDemo_Request_c` holds an `actor` and a `proc`, `m_demo.h:106-108`), `pluss_bridge_pos` (323) and `carde_program_p` (328). The calendar is its `time`.
    - **The host's layout is not the console's.** Pointers are 8 bytes, and a field such as `size_t` grows, so the console's offsets after the save do not hold. A port finds each field's span with `offsetof` and `sizeof` on the host.
    - **The random numbers** are `__qrand_idum` and `__qrand_itemp`, both file-static (`qrand.c:3-4`).
    - **The game's clocks** are `GAME`'s `frame_counter` (`game.h:31`) and `GAME_PLAY`'s `game_frame` (`m_play.h:103`), reached through `game_class_p` (`game.c:34`). `graph_proc` sets it for each game and clears it between games (`graph.c:312`, `331`). Play is the game whose `exec` is `play_main`, as `emu64_glue.c:565` tells.
    - **The actors** are reached through `GAME_PLAY`'s `actor_info` (`m_play.h:92`): eight lists, one for each part (`m_actor.h:1159-1167`), linked by `next_actor`. An actor's fields from `id` to `ground_y` (`m_actor.h:1106-1126`) hold no pointers. Its links and procedures, from `parent_actor` at 0x14C to `dlftbl` (1145-1155), are pointers.
    - **Pointers into main memory** compare by arena and offset in a dump, as main memory is an arena. Pointers into `sys_dynamic` compare by symbol, as it is in `ac_port`'s data (NOTES.md, `sys_dynamic`).
  - **Found in the build** (2026-11-09), which stopped it at a gap: two clean town replays dumped at tick 20000 cannot compare equal, whatever the manifest.
    - **A stale pointer into a game thread's stack.** Past the 21 variables that hold host pointers, the two dumps differ only in 12 bytes of main memory at +0x27dba: two pointers of the JUTConsole that `JUTException::createConsole` builds from `JW_Init` (`boot.c:618`). `JUTConsoleManager::setDirectConsole` removes it through `TNodeLinkList::Remove`, which splices its node into a local list on game thread `main`'s stack (`linklist.h:157`), and nothing clears the node after (`linklist.cpp:138`, where `clear_` is commented out). So the node keeps two pointers into a dead frame of that stack. On the console a game thread's stack is in main memory, and such pointers compare by arena and offset. On the host it is the host thread's, outside every arena, so they compare by value, and ASLR moves them. Any game leaves pointers into its stacks, stale ones among them, in its arenas and globals: the gap is sonarlib's.
    - **JUTConsole's list on a 64-bit host** (`JUTConsole.h:167`, `JUTConsole.cpp:379-380`): `JGadget::TLinkList<JUTConsole, -24>` names the console's offset of `mNode`, 24. On the host `mNode` is at 48, so the manager's list links through the console's `JKRDisposer` link instead, and the root heap's disposer list holds a broken entry for the console. Fixing it moves the stale pointers above into `mNode`, still in main memory.
    - **The empty ports' pads** (`contreaddata.c`): `osContGetReadData` copies its uninitialized local `padEx[4]`, and `osContGetReadDataEx` sets no buttons or sticks for a port with no controller (errno 8). So `padmgr_class.cur_pads[1..3]`, and the padding of its pads, hold the host stack's leftovers, host pointers among them: one run's `cur_pads[1].button` was 0xdd2f and the other's 0x2074. `zurumode_callback` feeds `cur_pads[1].button` to `zuruKeyCheck` (`zurumode.c:49`), so the game's state depends on where the host put its stack (decisions.md R18).
    - **Other variables that hold host pointers:** `CALLSTACK` (jaudio, `dvdthread.c`: task records with pointers into the host heap and stacks); `mMsg_window`, whose `request_data` union holds at +0x474 the upper half of an image pointer that a narrower member overwrote only the low half of, on the host; the adapter's statics; and dolphin_os's tables of `sl_os` handles and threads. `irqmgr_class.clients` points to a client on a game thread's stack, which compares by thread with this step's stacks.
    - **qrand's words in a dump.** `sl-symbols` drops names that start with `__` (`symbols.cpp:127-142`), so a dump cannot name `__qrand_idum` or `__qrand_itemp`. The hash covers them.
  - **Found again** (2026-11-09), with the stacks recorded and both port edits made, which stopped it at a second gap: three clean town replays' dumps still differ in a word of main memory, and the manifest cannot leave out the adapter's statics by name.
    - **The host's padding in a kit's struct.** The word is at +0x5ffffa4, the last 4 bytes of a `JKRAMCommand`'s `mMesgQueue` (+192). On the host `OSMessageQueue` is 52 bytes of fields and 4 of padding; on the console it is 32, with none. `sl_dolphin_os_queue_init` (`kits/dolphin_os/src/os.cpp:338-345`) sets each field and leaves the padding, which keeps the upper half of a host pointer that `JKRDvdAramRipper::callCommand_Async` wrote to the same heap memory earlier (`JKRDvdAramRipper.cpp:150`); ASLR moves it. On the console `OSInitMessageQueue` defined every byte of the queue. `sl_dolphin_os_mutex` has 4 such bytes after `count`, and `sl_dolphin_os_mutex_init` assigns `{}` (`os.cpp:640`), which C++ does not require to clear padding. Any game that initializes a queue or a mutex in memory it used before has these bytes, so the gap is the kit's.
    - **The adapter's statics by name.** A pattern matches a name or a demangled name (`symbols.cpp:154-158`). Two of the adapter's file-local variables share their names with the game's: `dolphin_gx.c`'s `frame` with `graph.c`'s and `padmgr.c`'s, and `ac_state.c`'s `names.0` with `famicom_emu.c`'s. A compiler numbers a function's statics in a file (`names.0`, `pacings.0`), so a name can also change when the adapter gains one. The symbol table keeps each file-local variable's file (`symbols_elf.cpp:195`), and `--list` prints it, but no pattern reads it. The file is the name the object file gave its source, here its base name, and the adapter's `main.c` shares it with the game's `src/main.c`, whose `l_serialMsgQ` and `serialMsgBuf` are the game's state. Global variables' names are unique in an executable.
    - **The port's build** does not build `sl-dump-compare`. `sonar_add_symbol_manifest` makes the target depend on `sl-symbols` only (`SonarTools.cmake:29`), so the port's `sl-dump-compare` was older than the stacks.
  - **The port's runs** (`main.c`):
    - A headless replay ends from a retrace callback (`stop_at_limit`, 287-300), so before the next boundary. A measured run ends at `--ticks`' limit. Once play has been reached it prints the measure, presents and `measured` lines and exits 0. Otherwise it prints a `limit` line and exits 1 (326-339).
    - `--measure` is refused in a window (1014) and with `--replay` (1022). The medians are allocated at open for `--ticks`' frames (1092-1103). A replay without `--ticks` runs to `UINT64_MAX`.
    - Headless runs mount no user directory (568-580).
    - The runtime starts at 528-538, after the port's setup and before the first tick.
- **Settled here:**
  - **The library** (`include/sonar/state.h`, new; `src/core/dump/state.cpp`, new, in the dump module, as both read the game's state at the boundary):
    - **The calls.** `sl_state_desc { const char* name; const void* data; size_t size; sl_state_hash_fn hash; void* user; }` and `sl_result sl_state_add(const sl_state_desc* desc)`. Either `data` with a nonzero `size` is given, or `hash`, never both. With `data`, the `size` bytes there are hashed as they lie. With `hash`, a `typedef void (*sl_state_hash_fn)(sl_state_hasher* hasher, void* user)`, the function is called with a hasher and `user`. It adds what it chooses with `void sl_state_hash_bytes(sl_state_hasher* hasher, const void* data, size_t size)`. A port uses it to leave out pointers and padding, or to walk a list. `sl_state_hasher` is opaque.
    - **Names and errors.** `name` is required, copied and unique. Names and sizes are not hashed, only the bytes. These fail with `SL_ERROR_INVALID_ARGUMENT`: a NULL desc or name, a name already added, both `data` and `hash`, or neither. When the entry or its name cannot be allocated, it fails with `SL_ERROR_OUT_OF_MEMORY`. Before `sl_init`, the call fails with `SL_ERROR_NOT_INITIALIZED`.
    - **Threads.** Any thread. An entry counts from the first boundary that begins after `sl_state_add` returns. Entries cannot be removed. `sl_shutdown` forgets them, after the overlay, input, render, windows and the runtime stop, beside the dumps' requests.
    - **The hash.** At each tick boundary, once anything has been added, the thread running the boundary hashes the entries in the order added into one 64-bit value. It uses `sl_hash_reset` with seed 0, `sl_hash_update` for each entry's bytes, and `sl_hash_digest`. This comes right after `dump_tick_boundary`. Then it calls the listener with the tick that begins and the hash. The listener is a `typedef void (*sl_state_listener)(uint64_t tick, uint64_t hash, void* user)`, set by `sl_result sl_state_listen(sl_state_listener fn, void* user)` (any thread; NULL clears it; `SL_ERROR_NOT_INITIALIZED` before `sl_init`). `sl_shutdown` clears it.
    - **What the hash at tick n means.** It is the state the game left at the end of tick n-1, the state a dump requested for tick n holds. The listener runs while no game thread does, so it must not wait for one. It may change the game's state, which the tick then sees.
    - **`uint64_t sl_state_hash(void)`:** the latest boundary's hash, set before the listener is called, so the listener reads the new value. It is 0 before the first boundary and with nothing added. Any thread.
    - **Cost.** With nothing added, a boundary reads one count.
  - **Game threads' stacks in dumps** (`src/core/dump/format.hpp`, `writer.cpp`, `compare.cpp`; os's threads):
    - **What a dump records.** For each game thread whose host thread has run game code or attached and has not finished, its os id, its name and its stack's range: from the stack's lowest address, as the host gives it, to an anchor that os takes in the thread's first frame of sonarlib's, before any game code (`host_main`, or the call to `sl_os_thread_attach`). Offsets below the anchor are then the same in two runs of one build, where the host's own bytes above it, such as its thread-local storage, may not be. The stack's bytes are not stored. The writer reads os's threads under os's lock.
    - **The format.** One chunk of a new type, `stack`, for each such thread. The version stays 1, as readers skip chunk types they do not know, and a dump without the chunk reads and compares as before.
    - **Comparing.** A pointer-sized word in a recorded stack resolves to the thread and its offset below the anchor. Two dumps of one build compare it by the thread's id and the offset; dumps of two builds by the thread's id alone, as a frame's layout is the compiler's. A word that points into a stack on one side only differs, as for arenas. The report reads it as `-> stack '<name>'-0x<offset>`.
    - **Why it is generic.** On the console a game thread's stack is in main memory, so its pointers compared by arena and offset there. Any game keeps pointers into its stacks in its arenas and globals, live ones and stale ones.
  - **The host's padding in a kit's structs** (`kits/dolphin_os/src/os.cpp`, `os.h`):
    - `sl_dolphin_os_queue_init` and `sl_dolphin_os_mutex_init` clear every byte of the game's struct with `memset` before they set its fields, so the bytes the host's layout adds are zero, as every byte was defined on the console. The rule, in os.h's header comment: initializing an object writes all of its bytes.
    - The build audits every kit function that initializes a struct at the game's address, in every kit, and clears the same way any whose host layout has padding. Its review names each function it read.
    - porting-model.md's 64-bit rules gain the general case: a struct that holds pointers has padding on the host that the console's did not, and code that sets each field leaves there whatever the memory held, a host pointer's half among it. A kit clears what it initializes. Game code that does the same is found by the clean dump compare and fixed as an R18 site.
  - **Patterns that name a file** (`src/core/dump/symbols.cpp`, `tools/symbols/main.cpp`, `cmake/SonarTools.cmake`):
    - A pattern also matches a file-local variable as `FILE:NAME`, FILE being the file the symbol table gives it: `dolphin_gx.c:*` matches every file-local variable of `dolphin_gx.c`. Names and demangled names match as before. A global variable has no file, as its name is unique.
    - When a pattern matches by FILE a variable whose file name two objects in the executable share, `sl-symbols` writes a warning naming the file, as it cannot tell them apart, and still writes the manifest.
    - `sonar_add_symbol_manifest` also makes the target depend on `sl-dump-compare`, which reads the manifest, so a port's compare is the build's.
  - **The port's registrations** (`port/adapter/ac_state.c`, new): made only with `--state-hashes`, so a run without it hashes nothing. The port adds them and sets the listener before `sl_runtime_start`, so the first boundary hashes them.
    - **`common_data`,** through a function that hashes the save's bytes, then each top-level field after the save by its `offsetof` and `sizeof` on the host, leaving out the fields that are or hold pointers.
      - **Padding.** The save's padding is hashed, as the card holds those bytes. The gaps between the top-level fields after the save are left out. Padding nested inside a field hashed as its bytes is hashed. A risk: that nested padding is whatever the game's code left there, which another compiler may leave otherwise. The hash matrix across compilers would find it, and the field would then be walked deeper.
    - **The random numbers' two words,** through `void qrand_state(const u32** idum, const u32** itemp)` (new). It is defined in `qrand.c` and declared in `qrand.h` under `SONAR_PORT`, and gives the two words' addresses. This is the same reach as `game.c`'s `SONAR_PORT` blocks, which call the adapter's glue (`game.c:19-21`, `206-208`). The game's code still calls no kit.
    - **The game's clocks:** with `game_class_p` set, its `frame_counter`, and while it is play, its `game_frame`.
    - **Play's actors:** for each of the eight lists in order, its count, then each actor's fields from `id` to `ground_y`, field by field, in list order. A boundary can fall while play's constructor or destructor runs, with the lists partly built or freed. The build settles what the walk reads then, under ASan, and NOTES.md says it.
    - **Left out:** the audio's state (`AG`, its random seed among it), the emulator's and the adapter's. The audio's state is the sound's own. The replay line checks it already: a window replay's replay line, with its `audio`, `loud`, `dsp` and `sound` fields, must equal the headless run's (NOTES.md, Replays).
  - **`--state-hashes <file>`.** A host path, replaced, with one line per boundary: `<tick> <hash>`, the tick in decimal and the hash as 16 hex digits.
    - The listener writes each line and flushes it, as runs end with `_Exit`.
    - The flag is allowed in every deterministic run: headless, measured, and a window's `--replay` or `--record`. It is refused in a window without either.
  - **`--dump <dir> --dump-tick <n>`.** These work as tick30's do, and are given together or not at all. `<dir>` is mounted writable as `dumps:` and created when missing, and `dumps:tick<n>.sldump` is requested for tick n. They are allowed in the runs `--state-hashes` is, with it or without it.
  - **The symbol manifest.** `sonar_add_symbol_manifest(ac_port ...)` writes `ac_port.slsym`. Its patterns are settled in the build: the game's globals, without variables that hold pointers into the host heap. Of those found (Found in the build), it leaves out `CALLSTACK`, `mMsg_window`, the adapter's variables and the kits', and NOTES.md gives each one's reason. The adapter's file-local variables are left out by file, `FILE:*` for each of its sources, and its globals by name. `padmgr_class`, `zuruKeyCheck` and `irqmgr_class` stay in. The clean runs' dumps then compare equal with no `--ignore` and with the arenas.
  - **The adapter's main file** is renamed `port/adapter/ac_port.c`, beside `ac_port.h`, as its `main.c` shares its file name with the game's `src/main.c`. `port/CMakeLists.txt` stops the configure when an adapter source's file name is a game source's, and `sl-symbols` writes no warning for the port's manifest.
  - **The empty ports' pads** (`src/static/libultra/contreaddata.c`): under `SONAR_PORT`, `osContGetReadData` zeroes `padEx` before `osContGetReadDataEx` fills it, so a port with no controller reads as no buttons and a centered stick on every host, its padding zero. On the console the leftovers were whatever the stack held, the same in each run; zero is the same on every host.
  - **JUTConsole's list** (`include/JSystem/JUtility/JUTConsole.h`, `src/static/JSystem/JUtility/JUTConsole.cpp`): under `SONAR_PORT`, the list's offset is `mNode`'s on the host, and a `static_assert` checks it. The build settled the spelling: `JUTCONSOLE_NODE_OFS`, -48 under `SONAR_PORT` and the original -24 otherwise, as the class is incomplete where `soLink_` names it; the `static_assert` compares it with `TLINKLIST_NODE_OFS(JUTConsole)` on any host. That `offsetof`, on a class that is not standard-layout, warns with `-Winvalid-offsetof`, so `port/CMakeLists.txt` sets `-Wno-invalid-offsetof` on `JUTConsole.cpp`, as it sets `emu64.c`'s options, and the port's build gains no warning.
  - **`--plant <n>`.** Given only with `--state-hashes`. At the boundary that begins tick n, after its hash, the listener adds 1 to one byte of `common_data.save` that the town replay neither reads nor writes from tick n on, so nothing else changes. The build chooses the byte, and NOTES.md names it.
  - **Refused, with exit 2:** `--state-hashes` or `--dump` in a window without `--replay` or `--record`; `--dump` without `--dump-tick` or the reverse; `--plant` without `--state-hashes`; `--measure --replay` without `--ticks`.
  - **`--measure` with `--replay`.** Allowed headless, with `--ticks`, which sizes the medians as in any measured run.
    - At `--ticks`' limit the run ends as any measured run does: with the measure, presents and `measured` lines and exit 0 once play has been reached, or a `limit` line and exit 1 before.
    - If the replay ends first, the run prints the measure and presents lines, then the replay line in place of `measured`, and exits 0.
    - A replay that `--ticks` cuts gives its state hashes up to the limit.
- **Files:**
  - **sonarlib:**
    - `include/sonar/state.h` (new);
    - `src/core/dump/state.cpp` (new), `dump.hpp`: the boundary's and the shutdown's calls;
    - `src/core/runtime/runtime_api.cpp`: the boundary; `src/core/runtime/init.cpp`: the shutdown;
    - the core's source list;
    - `tests/unit/core/state_test.cpp` (new), `tests/unit/core/c_headers.c`, `tests/CMakeLists.txt`;
    - the stacks: `src/core/dump/format.hpp`, `writer.cpp`, `compare.hpp`, `compare.cpp`, os's threads (`src/core/os/thread.cpp`, `cpu.hpp`), `tests/unit/core/dump_test.cpp`;
    - the padding: `kits/dolphin_os/src/os.cpp`, `kits/dolphin_os/include/sonar/dolphin_os/os.h`, `kits/dolphin_os/tests/os_test.cpp`, and any kit the audit finds;
    - the patterns: `src/core/dump/symbols.hpp`, `symbols.cpp`, `symbols_elf.cpp`, `tools/symbols/main.cpp`, `cmake/SonarTools.cmake`, `tests/unit/core/dump_test.cpp`;
    - `docs/platform.md`, `docs/validation.md`, `docs/architecture.md`, `docs/porting-model.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/ac_state.c` (new), `port/adapter/ac_port.h`, `port/adapter/main.c`, renamed `port/adapter/ac_port.c`;
    - `src/static/libc64/qrand.c`, `include/libc64/qrand.h`;
    - `src/static/libultra/contreaddata.c`; `include/JSystem/JUtility/JUTConsole.h`, `src/static/JSystem/JUtility/JUTConsole.cpp`;
    - `port/CMakeLists.txt`: the source, the manifest, the tests;
    - `port/tests/state_test.cmake`, `port/tests/state_measured_test.cmake` (new), `port/tests/record_test.cmake`;
    - `port/NOTES.md`.
- **Leaves out:**
  - **Window resizes during a replay,** which this step's row asked to change no hash: 9c's. No call or device-script step resizes a window during a run, and a virtual window's image is fixed at its create. 9c builds the live re-fit that a resize needs, and its proof already resizes a window between 4:3, 16:9 and 21:9 while a replay runs. That proof now checks the state hashes unchanged too.
  - **The whole town replay at 144 Hz and 360 Hz.** On lavapipe a measured run takes about 63 s for 3000 ticks at 144 Hz and 158 s at 360 Hz, so the replay's 24000 ticks would take about 8 and 21 minutes. 9f3b measures both rates over the replay's first 3000 ticks. 9f4's sweep runs them on the whole replay, extended.
  - **The hash matrix across compilers and hosts** (validation.md, Native determinism): private runners, with hosted CI at the end.
  - **Each entry's own hash.** The hash finds the first tick that differs, and the dump names the variable.
  - **The window line's state hash.** A window run writes its hashes to the file, as any other run does.
  - **Restoring a dump:** never (D31).
  - **A stack's bytes in a dump,** and pointers into the stacks of threads that have finished, which compare by value.
  - **Naming `__` variables in a dump,** such as qrand's: the hash covers them, and `sl-symbols`' rule stays.
  - **Dolphin's movies,** which 9f1 left to 9f3's dumps: decided with 9f4's spec, with the Dolphin traces of the town replay that the M6 exit asks for. 9f3b's hashes and dumps are the port's half of a trace.
- **Proof:**
  - **`core_state`** (`tests/unit/core/state_test.cpp`, new), in deterministic mode:
    - **Hashing.** Entries of bytes and of a function hash as `sl_hash_reset` with seed 0, `sl_hash_update` and `sl_hash_digest` do over what they add, in the order added. A pointer that a function leaves out changes no hash. A NULL desc or name, a name added twice, an entry with both `data` and `hash`, and one with neither each fail with `SL_ERROR_INVALID_ARGUMENT`; `sl_state_add` and `sl_state_listen` before `sl_init` fail with `SL_ERROR_NOT_INITIALIZED`.
    - **The listener.** It is called once at each boundary, ticks in order, and `sl_state_hash()` inside it gives its hash. An entry added between boundaries counts from the next. `sl_state_listen(NULL, NULL)` stops the calls, and the hash goes on. A dump requested for tick n holds the state hashed at n.
    - **A change in the listener.** A change made there at tick n leaves n's hash as it was and changes the hash from n+1.
    - **Nothing added.** The listener is never called, and `sl_state_hash()` is 0.
    - **Shutdown.** After `sl_shutdown` and `sl_init` again, no entries and no listener remain.
  - **`core_dump`,** extended:
    - **The record.** A dump written while a game thread waits records its stack, and a global holding the address of a local of that thread falls in the recorded range, at the offset below the anchor that the address gives.
    - **Comparing.** Two dumps of one build whose stacks lie at different addresses compare a pointer at the same offset below the anchor as equal, and at another offset as differing. Dumps of two builds compare it by thread alone. A pointer into a stack on one side only differs. A dump without stack chunks reads and compares as before.
    - **Patterns that name a file.** `FILE:*` and `FILE:NAME` match a file-local variable of FILE and no other file's of the same name, and no global; a name pattern matches as before. A FILE pattern that matches a variable of a file name two objects share is reported.
  - **`kit_dolphin_os`,** extended: a queue and a mutex initialized in memory filled with 0xff hold zero in every byte their fields do not, on a 64-bit host, and their fields as before.
  - **`ac_port_state`** (`port/tests/state_test.cmake`, new), on the town replay:
    - **Headless, twice,** with `--state-hashes`, `--dump` and `--dump-tick n`. Each exits 0 with `ac_port_replay`'s replay line, writes one line per boundary with ticks consecutive, and writes the dump. The two files are equal, and `sl-dump-compare --symbols ac_port.slsym` on the two dumps exits 0, with no `--ignore` and with the arenas compared.
    - **In a window,** `--unpaced`, run twice. The first run is uncapped (`--set sonar.video.pacing=immediate`). The second has interpolation off (`--set sonar.video.interpolation=false`). Each exits 0 with the headless replay line, and the headless file is a prefix of each run's file.
    - **Headless with `--plant`** at tick n-1, plus `--state-hashes`, `--dump` and `--dump-tick n`. Its hashes equal the clean run's to tick n-1 and differ from tick n. `sl-dump-compare --symbols ac_port.slsym` on its dump and a clean run's exits 1. It names `common_data` at the planted byte's offset as the first difference, and its summary gives one variable differing.
    - **The title replay measured** past its end (`tests/title_replay.txt`, 1201 ticks, with `--ticks 1500`): it exits 0 with the measure and presents lines and its replay line.
    - **Usage errors:** each refusal above exits 2 and writes no file.
    - The test takes about 4 minutes on lavapipe: two window replays at about 70 s each, and four headless runs.
  - **`ac_port_record`,** extended: its first record run and that recording's headless replay add `--state-hashes`, and the replay's file is a prefix of the record run's. (Settled in the build: a record run ends in the present loop, as a window's replay does, so the boundaries go on past its last recorded tick until the loop stops, as many as the host's timing gives. Its 1200 ticks gave 1201 lines in one run and 1204 in another, and the replay's 1200 were the same to tick 1199.)
  - **`ac_port_state_measured`** (`port/tests/state_measured_test.cmake`, new): `--measure --replay --ticks 3000 --state-hashes`, at `--present-hz 144` and `360`. Each run exits 0 with a `presents` line that has nothing backward or unexplained. Its file is a prefix of the file from a headless replay that the test runs itself. The two rates' `measured` lines are equal. The test takes about 4 minutes.
  - **Unchanged:** sonarlib's other tests, `dump_tick30` and `sweep_tick30` among them; the port's goldens, its play, replay and record lines, and its other tests. A line the pads' edit, JUTConsole's changes or the kit's clearing changes stops the step. A line that follows the host's date or timing, as NOTES.md says of `ac_port_record`, `ac_port_save`, `ac_port_window` and `ac_port_measure`, is compared in what those runs fix.
  - **JUTConsole's list:** its `static_assert` builds, and the clean runs' dumps hold the console's stale pointers in `mNode`, not its `JKRDisposer` link.
- **Gates:** sonarlib's dev, ci-clang, gpu and clang-format; asan and tsan on `core_state`, `core_dump` and `kit_dolphin_os`; the port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged.
- **Docs:**
  - **state.h:** the calls, the boundary and the listener's thread.
  - **platform.md:** State hashes, beside State dumps. State dumps' addresses, what is compared and the format: pointers into a game thread's stack compare by thread and offset, and only those into the host heap or another stack by value.
  - **validation.md:**
    - the port's sweep, item 1, by state hashes at each tick;
    - "Pointers and padding are excluded," restated: pointers are left out, and the gaps between fields a port hashes one by one. A structure registered as its bytes, such as a save the card holds, hashes its padding as it lies, and so does a field hashed as its bytes;
    - the hash matrix's hash, `sl_state_listen`'s.
  - **architecture.md:** the runtime row's "state dumps and hashes", and the lifetime.
  - **platform.md**, State dumps' what is compared, **`sl-symbols`' usage** and **SonarTools.cmake's comment:** patterns that name a file, and the warning.
  - **porting-model.md:** the 64-bit rules' row for the host's padding; **os.h:** the rule that initializing an object writes all of its bytes.
  - **The port's NOTES.md:** the registrations, `--state-hashes`, `--dump`, `--dump-tick`, `--plant`, `--measure` with `--replay`, the two tests and `ac_port_record`'s hashes; the manifest and each variable it leaves out, with its reason, and the adapter's sources by file; `ac_port.c` for `main.c`; "The edits on the path" gains `qrand_state`, the empty ports' pads and JUTConsole's list.
  - **roadmap.md:** row 9f3b done.

#### Step 9c1: the window followed

- **Does:** the GPU sink's main target follows the bound window. Its aspect is the window's, and its render scale by default the smallest that covers the window, from the present after the window changes, with no setting changed. Five changes in sonarlib and three in the port:
  1. **Following.** Each `sl_window_frame_begin` of the bound window records the window's pixel size and the two settings below, and the GPU sink, at the start of its next present, makes the main target again for them when they changed, as one change of the target.
  2. **`sonar.video.widescreen`,** on by default: off keeps the logical size, pillarboxed, as the console showed it.
  3. **`sonar.video.render_scale`,** 0 by default, the smallest whole scale that covers the window, or a fixed scale from 1 to 16.
  4. **`sl_window_set_size`,** which resizes a window, a virtual one too.
  5. **`sl_render_set_aspect` and `sl_render_set_scale` while following:** `SL_ERROR_BUSY`.
  6. **The port's `--resize`,** which resizes its window at a tick.
  7. **The port's window line,** which gains the main target's size.
  8. **The port's window tests,** with every run in a window but the first at render scale 1 and the state runs resized.
- **Why:**
  - **Nothing follows a window.** The GPU sink takes its aspect and scale from `sl_render_desc` or from `sl_render_set_aspect` and `sl_render_set_scale` (`gpu_sink.cpp:3278-3292`). The window system calls neither, and Animal Crossing's port sets neither (`ac_port.c:1126-1135`). Its 1280 × 960 window shows a 640 × 480 target, scaled up, and a 16:9 window shows it between bars.
  - **Nothing resizes a window during a run.** The window system has no call for it, and a virtual window's image is made once, at its create (`window.cpp:433`). The resizes during a replay that 9f3b left to 9c need both.
  - **It is the base of 9c2, 9c3 and 9d.** 9c2's widened views and 9d's anchored HUD place themselves on the display this step sizes.
  - **Every enhancement gets an off switch.** The window's aspect and the render scale above 1 each get one.
- **Read in source:**
  - **The aspect and scale** (`gpu_sink.cpp:47-56`, `3278-3322`, `3540-3544`): `display_width` widens the logical width by an even number of columns to an aspect, or keeps it for one no wider, or for 0 : 0. `set_scale` and `set_aspect` check the other's pending value against 16384 a side (`max_size`, `:42`) and set `pending_scale_` and `pending_display_`. The present applies both at its start, through one `apply_target`, which makes the targets, keeps the old ones when the GPU cannot, and points the windows at the new one (`set_gpu_image`). The frame's hash covers the views' anchors but neither the aspect nor the scale (render.h, `sl_render_set_aspect`, `sl_render_set_scale`, `:1467-1489`).
  - **The letterbox** (`swapchain_target.cpp:34-47`, `101-130`; `post_chain.cpp:311`): a window's present fits the main target into the swapchain image's size, from `acquire_swapchain_texture`, with bars on the sides that do not bind, and the post chain draws into the same box. A platform window's swapchain image follows its size already; only the target does not.
  - **The video settings** (`window.cpp:92-97`, `151-190`, `818-848`): `register_video_settings` registers each only when `sl_settings_find` misses it, all `SL_SETTING_APPLY_FRAME`. `settings_bind` registers them, installs the watch and binds the window. `frame_begin` applies the frame settings first (`:915-927`).
  - **A window's size** (`window.cpp:379-448`, `482-513`, `969-991`, `1020-1026`; `platform.hpp:63-98`; `sdl3_platform.cpp:119-136`, `399-420`): a virtual window keeps its size, at most 16384 a side (`:34`, `:389`), and its offscreen image, made at create and at a move to another device, at that size. `info` gives it as its pixel size at density 1. `read_pixels` reads at that size. A platform window's size and pixel size come from `platform::window_state`, from SDL. The platform has no call that sets a size, and its events have no resize: a resize reaches nothing but the swapchain.
  - **SDL** (`SDL_video.h`, `SDL_SetWindowSize`; SDL 3.4.18's `SDL_offscreenwindow.c:86-89`, `SDL_offscreenvideo.c:130-131`): a request, asynchronous on some systems, which a window manager may change or deny, with no effect on a fullscreen or maximized window. SDL's offscreen driver applies it at once and sends the resize. It has no fullscreen of its own: SDL sizes a fullscreen window to its display's bounds, 1024 × 768.
  - **The port** (`ac_port.c:900-956`, `1126-1135`, `1272-1287`): the main loop pumps, begins the window's frame, presents the latest frame at the window's alpha with the overlay over it, and presents the window. Its window is 1280 × 960, bound to the video settings, and its render description sets no scale and no aspect.
- **Settled here:**
  - **Following.** At each `sl_window_frame_begin` of the bound window, after its frame settings apply, the window system records the window's pixel size, from `info`'s `pixel_width` and `pixel_height`, and the two settings. The GPU sink reads them at the start of each present, as it applies a pending scale now, and when they give another target than the one it has, makes it in one `apply_target`. A window with no size, as when minimized, keeps the last. There is no resize event: the size is read at each frame, so an asynchronous resize, a display of another pixel density and a switch to fullscreen are all followed by the frame after the platform shows them. During a drag, each size a frame sees makes the target again. The null sink has no target and ignores it. Only the bound window is followed; other windows show the target letterboxed, as now.
  - **The aspect:** the window's pixel width : height while `sonar.video.widescreen` is on, so the target is `display_width`'s widening to it. Off, 0 : 0: the logical size, pillarboxed in a wider window, every anchor drawn as centered, since no columns are added.
  - **The scale:** `sonar.video.render_scale`'s, or with 0 the smallest whole scale at which the target's height covers its letterbox's height in the window: ceil(letterbox height / logical height), at least 1. 640 × 480 in a 1280 × 960 window is 2, and in 1920 × 1080 at 16:9 is 3. 9e's supersampling multiplies it.
  - **The 16384 limit.** The scale is kept and the aspect gives way: a target that would be wider than 16384 at the scale is made at the widest display width that fits, its added columns still even, and the window's letterbox shows bars beside it. A scale, the setting's or the automatic one, is at most the largest at which the logical width and height both fit, so a logical 1920 × 1080 takes 8 at most, and the automatic one is at most 16.
  - **`sonar.video.widescreen`:** bool, default on, `SL_SETTING_APPLY_FRAME`, labelled "Widescreen" with the help "Widens the game to the window's shape; off keeps the console's 4:3, with bars at the sides". It changes what is shown, never what is simulated, so a recording neither holds nor replays it.
  - **`sonar.video.render_scale`:** int, 0 to 16, default 0, `SL_SETTING_APPLY_FRAME`, labelled "Render scale" with the help "0 follows the window's size; 1 is the console's resolution", as `frame_limit`'s 0 is the display's rate. Not recorded, as above. 1 is its off switch, for the console's pixels or a weaker host.
  - **Both register** in `sl_window_settings_bind` with the other four, each only when `sl_settings_find` misses it.
  - **`sl_render_set_aspect` and `sl_render_set_scale`** return `SL_ERROR_BUSY` while the GPU sink follows a window: from the bound window's first `sl_window_frame_begin` until it is destroyed or another is bound. The target then keeps what it followed last. With no bound window they are as before, and `sl_render_desc`'s aspect and scale hold until the first frame of a bound window. A headless run never follows.
  - **`sl_result sl_window_set_size(sl_window window, uint32_t width, uint32_t height)`,** main thread:
    - a platform window takes the size in screen coordinates, as `sl_window_desc` does, through a new `platform::set_window_size` and `SDL_SetWindowSize`. It is a request: the window reaches the size, or the one the platform allows, when the platform applies it, and `sl_window_get_info` and the following show it from then. A fullscreen or maximized window ignores it, as SDL does;
    - a virtual window takes it in pixels at once: its image is made again at the size, black until its next present, and `sl_window_get_info` and `sl_window_read_pixels` give the new size. When the image cannot be made the window keeps its size and image, and the call returns `SL_ERROR_OUT_OF_MEMORY`;
    - `SL_ERROR_INVALID_ARGUMENT` for a stale window, a side of 0, or a virtual window's side above 16384; `SL_ERROR_UNSUPPORTED` when the platform refuses.
  - **The port:**
    - `--resize <tick> <width>x<height>`, with `--window`, up to 8, their ticks increasing: at the first pass of the main loop after the tick has begun, `sl_window_set_size` on the shown window, reported on stderr as `ac_port: resize <tick> <width>x<height>: <result>`, the result in `sl_result_string`'s words, `ok` for `SL_OK`. Refused with the usage and exit 2 without `--window`, past 8, with a tick not above the one before, or with a malformed size, each side a whole number from 1;
    - the window line gains `target <width>x<height>` from `sl_render_get_target_size` after the last present;
    - the render description stays without a scale or an aspect: the settings decide them.
- **Files:**
  - **sonarlib:**
    - `include/sonar/window.h`: `sl_window_set_size`, the two settings in `sl_window_settings_bind`'s list, following in `sl_window_frame_begin`;
    - `include/sonar/render.h`: `sl_render_set_aspect`'s and `sl_render_set_scale`'s `SL_ERROR_BUSY`;
    - `src/core/runtime/window.hpp`, `window.cpp`, `window_api.cpp`: the settings, the recorded size, `set_size`;
    - `src/core/runtime/swapchain_target.hpp`, `swapchain_target.cpp`: a virtual window's image made again at a new size;
    - `src/core/render/gpu_sink.cpp`: following at the present's start, the automatic scale, the limit, `SL_ERROR_BUSY`;
    - `src/platform/include/platform/platform.hpp`, `src/platform/sdl3/sdl3_platform.cpp`, `src/platform/null_platform.cpp`: `set_window_size`;
    - `tests/unit/core/window_test.cpp`, `tests/gpu/window_test.cpp`, `tests/gpu/present_test.cpp`;
    - `docs/rendering.md`, `docs/platform.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/ac_port.c`;
    - `port/tests/window_test.cmake`, `port/tests/window_replay_test.cmake`, `port/tests/record_test.cmake`, `port/tests/save_test.cmake`, `port/tests/state_test.cmake`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **The 3D views widened.** Without anchors every view is centered, so a 16:9 window shows the game at 4:3 in the middle of a widened target, between bars, as it does today. 9c2 marks the views.
  - **The culling hook,** 9c3's.
  - **The 2D layer's UI scale and safe area,** 9d's. Its anchored views are placed at the window's resolution already, from the same present.
  - **A render scale between whole numbers, and dynamic resolution,** 9e's.
  - **Holding the target during a drag.** Each size is followed, so the image is right at every frame of a drag. If making targets at each one proves too slow on a real host, a later step may hold the last until the size settles.
  - **A window's position, and its size's limits.** `sl_window_set_size` sets the size only.
- **Proof:**
  - **`core_window`:**
    - "the resolution settings": `sl_window_settings_bind` registers `sonar.video.widescreen`, bool, default on, and `sonar.video.render_scale`, int, 0 to 16, default 0, both `SL_SETTING_APPLY_FRAME` and not hidden, and keeps either a port registered first;
    - "a window's size": `sl_window_set_size` on a virtual window gives `sl_window_get_info` the new size and `sl_window_read_pixels` a black image of it; refused for a stale window, a side of 0 and a side above 16384, the window unchanged; a platform window, on SDL's dummy driver, which applies a size at once (`SDL_nullvideo.c:69-71`), returns `SL_OK` and `sl_window_get_info` shows the size. The test builds only with SDL (`tests/CMakeLists.txt:183`), so the null platform's `SL_ERROR_UNSUPPORTED` is shown by review.
  - **`gpu_window`** (`tests/gpu/window_test.cpp`), on a virtual window bound to the settings, at a logical 640 × 480:
    - "the target follows the window": 640 × 480, then `sl_window_set_size` to 854 × 480 (16:9), 1120 × 480 (21:9) and back to 640 × 480. After each, `sl_render_get_target_size` gives the old size until the next present and the new one after it: 640 × 480, 854 × 480, 1120 × 480, 640 × 480. A frame drawn in the middle reads back from the window at each size where the letterbox puts it;
    - "widescreen off keeps the logical size": at 1120 × 480 with the setting off, the target is 640 × 480 and its pixels are byte for byte the 640 × 480 run's, pillarboxed in the window, and the settings' change takes it back to 1120 × 480 from the next present;
    - "the render scale follows the window": 1280 × 960 gives 1280 × 960 at 0, and 640 × 480 with the setting at 1, and 1920 × 1440 at 3; 1708 × 960 at 16:9 gives 1708 × 960. At a small logical size, a fixed scale of 16 in a window far wider than 16:9 gives a target 16384 wide. At a logical 2048 × 16, a fixed scale of 16 gives the target of 8, 16384 × 128;
    - "following refuses the explicit calls": `sl_render_set_aspect` and `sl_render_set_scale` return `SL_ERROR_BUSY` from the bound window's first frame, and `SL_OK` again after it is destroyed, the target keeping its last size;
  - **`gpu_present`** (SDL's offscreen driver on lavapipe): a platform window bound to the settings, made at 640 × 480 and resized with `sl_window_set_size` to 854 × 480, gives a target of 854 × 480 from the present after `sl_window_get_info` shows the size. `sonar.video.mode` set to borderless then takes SDL's 1024 × 768 bounds, and the target becomes 1280 × 960, 4:3 at the automatic scale 2.
  - **Not tested:** a minimized window keeping the target. No driver the tests run on minimizes a window, so it is shown by review.
  - **`ac_port_window`:** its first run keeps the defaults, and its window line ends with `target 1280x960`: the 1280 × 960 window at the automatic scale 2. Its other runs that draw, and every run in a window of `ac_port_window_replay`, `ac_port_record`, `ac_port_save` and `ac_port_state`, take `--set sonar.video.render_scale=1`, so lavapipe draws what it drew before and their time is as before. Each test that reads the window line's end reads `target 640x480` after the cards. Among its runs that must exit 2 with the usage: `--resize` without `--window`, a ninth `--resize`, a tick not above the one before, and the sizes `640`, `640x`, `0x480` and `640x480x2`.
  - **`ac_port_state`'s two window runs** (9f3b's), uncapped and with interpolation off: each with `--resize 6000 1280x720 --resize 12000 960x720 --resize 18000 1680x720` and render scale 1, its state hashes and replay line are the headless run's, and its window line ends with `target 1120x480`. Its stderr holds the three resizes' lines, each ending in `ok`.
  - **Unchanged:** sonarlib's other tests; the port's goldens and its other tests' lines.
- **Gates:** sonarlib's dev, gpu, ci-clang and clang-format; asan on `core_window` and `gpu_window`, and tsan on `core_window`. The tsan preset has no gpu tier: in a tree with one, `gpu_window`'s cases pass and every report is of lavapipe's or SDL's own locks and memory, none of sonarlib's. The port's `ctest` against sonarlib's master, with the disc, Dolphin and lavapipe, none skipped and the goldens unchanged.
- **Docs:**
  - **window.h:** `sl_window_set_size`; the settings; following in `sl_window_frame_begin`.
  - **render.h:** `SL_ERROR_BUSY` on `sl_render_set_aspect` and `sl_render_set_scale`.
  - **rendering.md:** Logical coordinates, resolution and widescreen: following the window in core, the automatic scale, the limit; the render scale's setting taken.
  - **platform.md:** the settings table's rows for the two settings; `sl_window_set_size`.
  - **The port's NOTES.md:** `--resize`, the window line's `target`, the tests' render scale. **README.md:** the two settings among the player's.
  - **roadmap.md:** row 9c1 done.

#### Step 9c2: the 3D views widened

- **Does:** on a display wider than the logical size, a game's views of its world fill the display and see further to the sides, with the 4:3 picture unchanged in the middle, and its other views stay in the middle. Seven changes in sonarlib and three in the port:
  1. **`sl_view_wide_anchor`,** the rule a kit marks its views by when its middleware does not say what a view is for: a perspective view of the whole logical width is stretched, and every other view is centered.
  2. **The emu64 kit's views** take that anchor.
  3. **`SL_EMU64_TAG_ANCHOR`,** a marker in a display list that sets the anchor of the draws after it, for HUD a game draws in a view of its world.
  4. **The frame's clear** becomes a view of the whole display, in the GX front end and in the kit, so a widened display is cleared to its edges.
  5. **`sl_render_get_target_layout`,** which gives the main target's logical size, the columns the display adds and the render scale.
  6. **`sl_goldens_display`,** which gives a goldens run a display of a size, and captures that hold the columns the display adds.
  7. **`sl-capture compare --added`,** which compares a widened frame's middle with the reference.
  8. **The port's wipes,** marked stretched.
  9. **The port's `--display`,** with `--goldens`, and `--set` with it.
  10. **`ac_port_goldens`** at 16:9, at 21:9, and with widescreen off in a 16:9 display.
- **Why:**
  - **No kit marks a view.** The emu64 kit's views leave their anchor 0, centered (`record.cpp:214-254`), and so do the GX front end's (`gx_frontend.cpp:1342-1356`). Since 9c1 a 16:9 window makes a 854 × 480 target, and the game is drawn 640 wide in its middle between bars.
  - **A rule belongs to the library.** emu64 has no call that says what a view is for: the game loads a projection matrix, a viewport and a scissor. Every kit over middleware of that kind needs the same reading of them, so the rule is core's and the kit calls it.
  - **A view's clear stays inside the view.** A view clears only inside its viewport and scissor (render.h, `:970`), placed by its anchor. The frame's clear is the first view's (`gx_frontend.cpp:1349-1353`, `record.cpp:242-246`), so on a widened display it would clear the middle and leave the sides black behind the world.
  - **A goldens run has no display.** It runs with no window, and only a bound window is followed (Step 9c1). No test can show a frame at 16:9.
  - **A capture cannot hold a widened frame.** It reads `shown` in the target's pixels from the top-left (goldens.h, `:34-37`; `goldens.cpp:250-312`), and the port gives the rectangle the VI shows of the logical frame. On a widened target the logical frame begins half the added columns in, so the same numbers would name another place.
  - **A wipe is drawn in a view of the world's kind.** Animal Crossing's wipes are models under a perspective projection of the whole frame. Drawn as the widened projection shows them, they would cover the middle only.
- **Read in source:**
  - **Anchors in core** (render.h, `:958-989`, `:1056`, `:1193`; `gpu_sink.cpp:1434`, `3382-3390`, `3747`; `null_sink.cpp:191`, `225`): a stretched view's viewport and scissor stretch across the display and its projection widens. In it a centered draw is drawn as the widened projection shows it, a left or right one keeps its shape against that edge, and a stretched one stretches across the display as the game drew it. Other views ignore a draw's anchor. A viewport of zero width is the whole target, the whole display in a stretched view, and a scissor of zero width is none. The frame's hash covers each view's and each draw's anchor. A draw's clip position is widened about the display's middle by a whole number of pixels, so the middle 640 columns of a stretched view's picture are its 4:3 picture, but for the dither (settled in the build, below).
  - **The kit's views** (`record.cpp:214-289`; `replay.cpp:156-157`, `516-538`; `record.cpp:119-137`): `append_view` is the one place a view is made, for the world's draws (`world_view`) and for rectangles (`ndc_view`, the identity camera and a unit orthographic projection). A projection is a perspective when emu64's own test says so, and its row 3 is then 0, 0, -1, 0; an orthographic one's is 0, 0, 0, 1. The kit's frame is 640 × 480: the viewport and scissor a task starts with.
  - **The kit's markers** (gfx.h, `:20-30`; `compile.cpp:586-599`; `replay.cpp:318-321`; `replay.hpp:121-131`; `record.hpp:23-24`; `emu64.cpp:133`): an owner or part marker is a `G_NOOP` with a tag, which emu64's `dl_G_NOOP` only logs. It ends the model being compiled, replays through the visitor, and a marker that opens or closes nothing counts in `strays`.
  - **The clears** (`gx_frontend.cpp:1304-1356`; gx_frontend.h, `:108-121`; `record.cpp:181-185`, `242-252`; `emu64.cpp:119-121`; emu64.h, `:54-56`): the front end's first record gives its first view the clear flags, and adds a view with the current projection, viewport and scissor when it gathered nothing. The kit gives them to the first view a task adds, when the port set a clear. GX clears the rectangle the copy reads, whatever the viewport and scissor (Dolphin, `BPStructs.cpp:378-387`, which clears `srcRect`).
  - **The goldens** (goldens.h; `goldens.cpp:250-312`; `capture.cpp:1160-1286`): a capture presents at alpha 1, reads the main target back, and writes `shown`'s rectangle of it. `sl-capture compare` takes each scene's size from the port's line, and crops a larger reference from column `x mod 16`. It never reads the PPM's own size against the line's.
  - **Following** (`window.cpp:990-1016`; `pacer.cpp:7-28`; `gpu_sink.cpp:3349-3353`, `3576-3590`; `init.cpp:62-69`): `sl_window_frame_begin` of the bound window records its size and the settings, and the next present makes the target. It then waits as the window's pacing asks, which under `SL_PACING_IMMEDIATE` is never, and with interpolation off for a frame not yet presented, for at most 100 ms. A virtual window opens nothing on the desktop, whatever the video driver (window.h, `:117-123`). `sl_shutdown` closes the goldens before the renderer and the window system.
  - **Animal Crossing** (`m_view.c:217-300`; `m_fbdemo_wipe1.c:70-116`; `m_fbdemo_triforce.c:18`, `54-84`; `m_play.c:675-704`; `m_fbdemo_fade.c:54-64`; `m_submenu_ovl.c:80-153`; `emu64_glue.c:299-317`, `587-618`):
    - play's view of the world is a perspective, with the viewport and scissor 0, 0, 640, 480;
    - the clock, the item bubble, the dialogue, the title's logo and the menus are drawn under orthographic projections, and the text, icons and fades as rectangles;
    - a menu's models, such as the inventory's player in 256 × 256, are perspectives in viewports of their own;
    - the wipes between scenes load a 60° perspective and a look-at, then draw a model that covers the frame: `wipe1_modelT`, or `ef_wipe1_modelT` to `ef_wipe3_modelT` for the shaped ones. The fades are rectangles;
    - the port gives a capture the rectangle the VI shows, 598 × 464 at 20, 6 in play;
    - a part marker in one list is written by `ac_emu64_part_open_at`, which writes nothing without the kit.
- **Settled here:**
  - **`sl_anchor sl_view_wide_anchor(const sl_view_desc* view, uint32_t width)`,** in render.h, for a logical width `width`. Any thread, with or without the render module, as it reads only its arguments.
    - `SL_ANCHOR_STRETCH` for a perspective view of the whole width;
    - a perspective: the projection's row 3 has a column from 0 to 2 that is not zero, so the clip w follows the position;
    - of the whole width: its viewport has zero width, or begins at or left of column 0 and ends at or right of column `width`; and its scissor has zero width, or does the same;
    - `SL_ANCHOR_CENTER` for every other view, for NULL and for a width of 0.
    - **The reasons.** A perspective view of the whole frame is a camera's view of a scene, and there is more of the scene to show. An orthographic view is laid out against the frame, in its pixels, so widening it would misplace or stretch what it holds. A view of part of the width sits among 2D drawn around it, such as a model in a menu's box, and stays with that 2D.
    - It is a default. A kit whose middleware says what a view is for sets the anchor from that, and a port corrects a view the rule reads wrongly through its kit.
  - **The emu64 kit's views.** `append_view` sets the anchor to `sl_view_wide_anchor` of the view and 640, after the viewport is turned upright. So the world's views stretch, and the orthographic views, the rectangles' views and the menus' model views are centered.
  - **`SL_EMU64_TAG_ANCHOR`, 0x55,** in gfx.h. A `G_NOOP` of this tag whose w1 is an `sl_anchor` sets the anchor of every draw the kit records after it in the task: instances, CPU draws and rectangles. A task starts centered. Core reads a draw's anchor only in a stretched view, so the marker changes nothing in the others. A w1 above `SL_ANCHOR_STRETCH` sets nothing and counts in `strays`. It ends the model being compiled, as the other markers do, so no model holds draws of two anchors.
  - **The frame's clear.** A clear of the frame is a view of its own before the frame's other views: no viewport and no scissor, anchored `SL_ANCHOR_STRETCH`, with both clear flags, the clear's colour and depth, the identity camera and projection, and no draws. It clears the whole display.
    - The front end's first record adds it first, and its gathered views carry no clear. With nothing gathered it is the only view the record adds.
    - The kit adds it before the first view each task adds, when the port set a clear, and that view carries no clear. A clear view core refuses counts in `view_overflows`, and the next view tries again, as the flags did.
    - At the logical size it clears what a first view of the whole frame cleared. A first view of part of the frame no longer bounds the clear, as on the console.
  - **The dither on a wider display** (settled in the build: a 16:9 frame's middle was not the 1x frame's). `SL_COMBINER_OUTPUT_RGBA6_DITHER`'s 2 × 2 pattern was laid from the target's top-left pixel (`mesh_combiner.frag.hlsl:525-531`). A 16:9 display of 480 rows puts the logical frame 107 columns in, an odd count, so the pattern fell a column off the console's: 238 342 of a play frame's 277 472 pixels differed from the 1x frame's by a dither step. At 21:9, 240 columns in, 52 did.
    - The pattern starts where the view's logical frame does: at the pixel of the target its column 0 and row 0 land on, a stretched view's being the centered frame's. So a centered view's picture and a stretched view's middle are dithered as at the logical ratio, and a view anchored left or right keeps its pattern where it is placed. In a window's 2D layer the pattern starts at the game's picture, not at the window's corner.
    - At the logical ratio the frame begins at the target's corner, and nothing changes.
    - A draw anchored left or right in a stretched view moves by columns of its own and takes the view's pattern, so it is a column off its 4:3 pattern where the frame begins an odd count of pixels in. Its batch shares one fragment block with draws of other anchors (`gpu_sink.cpp:3876`), and no port draws one yet.
  - **The other views of the GX front end** stay centered. It is the reference recorder, and what Animal Crossing draws through it beside the kit is 2D.
  - **`sl_result sl_render_get_target_layout(sl_target_layout* out)`,** in render.h, any thread, with `sl_render_get_target_size`'s errors. `sl_target_layout` holds `width` and `height`, the logical size; `added_columns`, the logical columns the display adds, half on each side, 0 at the logical ratio; and `scale`, the render scale. It is the layout the latest present left, or the init's before the first. The target is (`width` + `added_columns`) × `scale` wide and `height` × `scale` high, and the logical frame begins `added_columns` / 2 × `scale` pixels from its left.
  - **`sl_result sl_goldens_display(uint32_t width, uint32_t height)`,** in goldens.h, main thread, after `sl_goldens_open`, once.
    - It makes a virtual window of that size in pixels, paced `SL_PACING_IMMEDIATE` so that no capture waits for a refresh, and binds it to the video settings (`sl_window_settings_bind`). That window is the run's display: the main target follows it through `sonar.video.widescreen` and `sonar.video.render_scale`, as a player's window is followed.
    - Each capture begins a frame of the display (`sl_window_frame_begin`) before its present, so the settings apply and the target follows from the first capture. The capture still reads the main target. Nothing presents the window: its own image is the 2D layer's and the post chain's, which 9d's goldens read.
    - The window system must run, started before the render module as for any window. `SL_ERROR_NOT_INITIALIZED` while the goldens are closed or the window system is stopped; `SL_ERROR_ALREADY_INITIALIZED` for a second display; `SL_ERROR_INVALID_ARGUMENT` for a side of 0 or above 16384; `SL_ERROR_UNSUPPORTED` when the window system makes no window, which it logs; `sl_window_settings_bind`'s error as it comes, the window destroyed.
    - `sl_goldens_close` destroys the window.
  - **A capture on a widened target.** `shown` is a rectangle of the logical frame, in its pixels at the render scale from the logical frame's top-left, and must lie inside it. The PPM holds `shown`'s rows, and the target's columns from `shown.x` for `shown.width` plus the added columns at the render scale: `shown` in the middle, and half the added columns beside it on each side, so the margin a port crops from the logical frame is cropped from each edge of the display. With no added columns it is what it was. The line in `scenes.tsv` keeps `shown`'s four numbers.
  - **`sl-capture compare --added <columns>`,** 0 by default and even. Each port frame must be the line's width plus `columns` wide and the line's height high, a check that is new at 0 too. The frame is compared in its middle, from column `columns` / 2 for the line's width, by the rules there are. The columns beside it are not compared.
  - **Where widescreen goldens come from.** The port's own frames at 16:9 and 21:9, their middle against Dolphin's 1x frame at the 1x tolerance.
    - Dolphin's widescreen hack is not a reference: it widens every perspective projection, the wipes' and the menus' models' too, stretches the 2D, and dumps the frame squeezed into 640 columns.
    - The port's frames cannot be committed, since they are the game's pictures.
    - Nothing shows what the sides should hold, so their mechanism is proved in sonarlib, with pixels the tests work out: a kit's view by its shape, a stretched view's draws at the sides, the clear to the edges, a marked draw across the display.
  - **How a headless run takes an aspect.** Through a display, never through a call of its own: `sl_goldens_display` makes the virtual window, and the settings a player has decide the target. So a golden at 16:9 runs the code a 16:9 window runs, and widescreen off in that display is the setting's off switch itself.
  - **The port:**
    - `ac_emu64_anchor_at(Gfx** gfx_pp, u32 anchor)`, in the emu64 glue, writes an anchor marker at `*gfx_pp` and steps past it, or writes nothing without the kit. `fbdemo_wipe1_draw` and `fbdemo_triforce_draw` call it with `SL_ANCHOR_STRETCH` before the wipe's model and with `SL_ANCHOR_CENTER` after it. A wipe then covers the display as it covered the frame. The shaped wipes' circles become ellipses on a wide display; a wipe that keeps its shape and still covers needs 9d's scaling.
    - `--display <width>x<height>`, with `--goldens`: the run starts the window system before the render module, calls `sl_goldens_display` after `sl_goldens_open`, and takes each `--set` as an override, with no settings file and no user directory. Each `--set` must name a setting the display registered, one of the video settings. Refused with the usage and exit 2: `--display` without `--goldens`, a malformed size, `--set` with `--goldens` and no `--display`, and a `--set` of another key.
    - The headless runs and `--goldens` without `--display` are as they were, with no window.
- **Files:**
  - **sonarlib:**
    - `include/sonar/render.h`: `sl_view_wide_anchor`, `sl_target_layout`, `sl_render_get_target_layout`;
    - `src/core/render/render_api.cpp`, `render.hpp`, `resolve.cpp`, `sink.hpp`, `gpu_sink.cpp`, `gpu_sink_none.cpp`, `null_sink.cpp`: the rule and the layout;
    - `src/core/render/gpu_sink.cpp`, `shaders/mesh_combiner.frag.hlsl`: the dither's start;
    - `include/sonar/goldens.h`, `src/core/goldens.cpp`: the display and the widened capture;
    - `kits/emu64/include/sonar/emu64/gfx.h`, `emu64.h`; `kits/emu64/src/compile.hpp`, `compile.cpp`, `replay.hpp`, `replay.cpp`, `record.hpp`, `record.cpp`, `emu64.cpp`: the views' anchors, the marker, the clear view;
    - `gx-frontend/include/sonar/gx_frontend.h`, `gx-frontend/src/gx_frontend.cpp`: the clear view;
    - `tools/capture/capture.cpp`: `--added`;
    - `tests/unit/core/render_test.cpp`, `tests/gpu/render_test.cpp`, `tests/gpu/goldens_test.cpp`, `tests/unit/tools/capture_test.cpp`, `kits/emu64/tests/compile_test.cpp`, `record_test.cpp`, `emu64_test.cpp`, `gx-frontend/tests/gx_frontend_test.cpp`;
    - `docs/rendering.md`, `docs/validation.md`, `docs/porting-model.md`, `docs/roadmap.md`.
  - **The port:**
    - `port/adapter/include/port/emu64_glue.h`, `port/adapter/emu64_glue.c`: `ac_emu64_anchor_at`;
    - `src/game/m_fbdemo_wipe1.c`, `src/game/m_fbdemo_triforce.c`: the two calls in each;
    - `port/adapter/ac_port.c`: `--display`, and `--set` with it;
    - `port/tests/goldens_test.cmake`, `port/tests/window_test.cmake`;
    - `port/NOTES.md`, `port/README.md`.
- **Leaves out:**
  - **The 2D on a wide display,** 9d's. Every orthographic view and rectangle stays in the middle at its 4:3 place. So the fades, which are rectangles of the frame, the fader of the boot menu, and a background a scene draws as 2D cover the middle only: a fade to black leaves the world's sides lit, and the Nintendo logo's screen shows the clear's colour beside it. 9d anchors each.
  - **The world's edges,** 9c3's. The game culls against its 4:3 frame, so objects and ground may be missing in the sides, or appear as they cross into the middle. This step proves the views widen; it claims nothing of what the sides hold.
  - **Anchors for the GX front end's views.** A port that draws its world through the front end marks them when one needs it.
  - **A wipe that keeps its shape,** with 9d's scaling.
  - **Reading the display's own image in a capture,** with the 2D layer and the post chain: 9d's goldens.
  - **Goldens above render scale 1** for the port. `sl_goldens_display` and the capture take a scale, proved in `gpu_goldens`.
  - **HUD drawn in the world's view by a draw of its own,** such as a quad fixed to the camera. None was found in Animal Crossing beside the wipes, and the survey did not read every actor. One found is a gap, settled as the wipes are, with a marker at its draw.
- **Proof:**
  - **`core_render`:** "a view's anchor on a wider display": `sl_view_wide_anchor` at width 640 gives `SL_ANCHOR_STRETCH` for a perspective projection with no viewport and no scissor, with both 0, 0, 640, 480, and with both reaching past the frame on each side; `SL_ANCHOR_CENTER` for an orthographic projection in each of those, and for a perspective one in a viewport 192, 112, 256, 256, in one 0, 0, 320, 480, in one that begins at column 1, and under a scissor 16, 0, 608, 480; and `SL_ANCHOR_CENTER` for NULL and for width 0.
  - **`kit_emu64`:**
    - "a view's anchor is its shape's": a task that loads a perspective and draws at the task's first viewport records a view anchored `SL_ANCHOR_STRETCH`; after an orthographic load, `SL_ANCHOR_CENTER`; a perspective in a 256 × 256 viewport, `SL_ANCHOR_CENTER`; a rectangle's view, `SL_ANCHOR_CENTER`;
    - "an anchor marker sets the anchor of the draws after it": an instance, a CPU draw and a rectangle recorded after a marker of `SL_ANCHOR_STRETCH` each carry it, and those before it and after a marker of `SL_ANCHOR_CENTER` are centered; the next task starts centered; a marker with w1 4 changes nothing and adds 1 to `strays`;
    - "an anchor marker ends a model": two runs of triangles with a marker between compile to two models, as with an owner marker;
    - "the copy clear is a view of the whole display": after `sl_emu64_set_clear` a task's first view is the clear view, with no viewport, no scissor, `SL_ANCHOR_STRETCH`, both flags and the colour and depth, and the view after it has no flag; a task with no draw adds no view; without `sl_emu64_set_clear` no view clears. It replaces "the copy clear clears each later task's first view, colour and depth";
    - "a clear view core refuses counts in view_overflows, and the view after tries again": at one view a frame, the clear view takes it and the task's two views count 2; with the frame's view taken before the task, the clear view is refused at each of the task's two views, 4 in all.
  - **`gx_frontend`:**
    - "a frame's first record clears the display": the first view `sl_gxf_record` adds is the clear view, as above with the copy clear's colour and depth, and the gathered views after it have no flag and their anchors centered; with nothing gathered it is the only view, and `sl_gxf_record_more` adds none. It replaces "a frame's first record clears with nothing gathered, and a later one adds nothing";
    - the six other cases that count a frame's views count one more.
  - **`gpu_render`:**
    - "a clear view clears a wider display to its edges": at 16:9 over 640 × 480, a frame of a clear view and a centered view that clears to another colour reads back the first colour in columns 0 to 106 and 747 to 853 and the second in 107 to 746, at every row; at the logical ratio the same frame is the second colour throughout;
    - "a dither's pattern starts at the logical frame": at 16:9 over 640 × 480 a dithered combiner draw, in a centered view and then in a stretched one, reads back in columns 107 to 746 byte for byte what it reads back at the logical ratio, where its neighbouring pixels differ, so the pattern is seen;
    - "the main target's layout": `sl_render_get_target_layout` gives 640, 480, 0, 1 after init; 214 added columns from the present after `sl_render_set_aspect(16, 9)` and not before it, 480 at 21:9, and scale 2 after `sl_render_set_scale(2)`, each with `sl_render_get_target_size` the product; `SL_ERROR_INVALID_ARGUMENT` for NULL, `SL_ERROR_UNSUPPORTED` on the null sink, `SL_ERROR_NOT_INITIALIZED` while stopped.
  - **`gpu_goldens`,** at a logical 64 × 64 with a display of 96 × 64, which adds 32 columns:
    - "a display widens a capture by its added columns": with `shown` 8, 4, 48, 56 the PPM is 80 × 56; its columns 16 to 63 are the run's PPM without a display, byte for byte; a stretched view's clear colours the 16 columns on each side, and a centered view's leaves them black; `scenes.tsv` holds `shown`'s numbers;
    - "widescreen off in a display keeps the capture": with `sonar.video.widescreen` overridden to off the PPM is 48 × 56 and byte for byte the run's without a display;
    - "a display's render scale": with `sonar.video.render_scale` overridden to 2 and `shown` 16, 8, 96, 112 the PPM is 160 × 112;
    - "a display is refused where it cannot be made": `SL_ERROR_NOT_INITIALIZED` before `sl_goldens_open` and without the window system, `SL_ERROR_INVALID_ARGUMENT` for a side of 0 and of 16385, `SL_ERROR_ALREADY_INITIALIZED` for a second; after `sl_goldens_close` and a new open a display is made again; a `shown` that reaches past the logical frame fails its capture with `SL_ERROR_INVALID_ARGUMENT`, though it lies inside the widened target.
  - **`tools_capture`:** "compare takes the columns a display adds": a port frame 8 columns wider than its line, the reference in its middle and other pixels beside it, passes with `--added 8` and fails with none; a frame of the line's width fails with `--added 8`; a frame of another height fails; `--added 7` is refused with the usage.
  - **`ac_port_goldens`:** after its two runs at 1x, three more of the kit's drawer on the same package and seed, each with its sixteen scenes:
    - `--display 854x480`: the play scenes' PPMs are 812 × 464 and the logo's 854 × 480, and `sl-capture compare --added 214` passes every scene at the 1x tolerance;
    - `--display 1120x480`: 1078 × 464 and 1120 × 480, with `--added 480`;
    - `--display 854x480 --set sonar.video.widescreen=false` (settled in the build: an override's text is TOML's, and a bool takes `true` or `false`, so `=0` was refused): `sl-capture compare` passes with no `--added`, and each PPM is byte for byte the 1x run's.
  - **`ac_port_window`:** among its runs that must exit 2 with the usage: `--display 854x480` without `--goldens`; `--goldens` with `--display 854`; `--goldens` with `--set sonar.video.widescreen=false` and no `--display`; `--goldens` with `--display 854x480 --set sonar.input.none=1`.
  - **By eye, once, at the build:** a play scene's frame at 16:9 and at 21:9 shows the world to the display's edges with the title's logo in the middle, recorded in the port's NOTES.md with what the sides lack. 9c3's goldens prove the edges.
  - **Changed once:**
    - every frame hash in the port's report lines, for the views' anchors and the clear view. No test holds one; NOTES.md's example lines are written again;
    - `kit_emu64`'s pinned frame hash (`record_test.cpp:315`). Its scene's view is a perspective of the whole frame, so it is stretched now, and the frame's hash covers a view's anchor. The pin is written again, as its comment asks of a change to the recorder. With that view's anchor left centered the old pin holds, measured once at the build.
  - **Unchanged:** sonarlib's scene goldens, measured with the clear view before this spec; the port's 1x goldens' PPMs, byte for byte those of the commit before, compared once at the build; the port's state hashes, simulation lines and `ac_port_diff`'s line.
- **Gates:** sonarlib's dev, gpu, ci-clang and clang-format; asan on `core_render`, `kit_emu64`, `gx_frontend` and `tools_capture`; asan-gpu on `gpu_render`, `gpu_goldens` and `gpu_window`, since the GPU sink changes; `gpu_goldens` in a tsan tree with the gpu tier, every report lavapipe's or SDL's own. The port's `ctest` against sonarlib's branch, with the disc, Dolphin and lavapipe, none skipped.
- **Docs:**
  - **render.h:** `sl_view_wide_anchor`; `sl_target_layout` and `sl_render_get_target_layout`; `sl_render_read_pixels` names the layout for a widened target; where `SL_COMBINER_OUTPUT_RGBA6_DITHER`'s pattern starts.
  - **goldens.h:** `sl_goldens_display`; `shown` and the PPM on a widened target; the header's "with no window".
  - **gfx.h:** `SL_EMU64_TAG_ANCHOR`. **emu64.h:** the views' anchors, the clear view under `sl_emu64_set_clear`, `strays`.
  - **gx_frontend.h:** the clear view under `sl_gxf_record` and `sl_gxf_record_more`.
  - **rendering.md:** Logical coordinates, resolution and widescreen: the rule for a view's anchor and who sets it, the clear of the display, the layout, what is in core today; a run that binds no window never follows, where it said a headless run.
  - **validation.md:** Port goldens: the display, the widened capture, `--added`, the widescreen goldens' reference and what they do not show; `sl-capture compare`'s line in the tools' list.
  - **porting-model.md:** the goldens test's line gains the widescreen runs.
  - **The port's NOTES.md:** `--display`, the anchor marker and the wipes among the edits on the path, the goldens test's three runs, the new hashes, what a wide window shows until 9c3 and 9d. **README.md:** widescreen as it stands.
  - **roadmap.md:** row 9c2 done.

## M7: JSystem and Twilight Princess

Twilight Princess is the second test platform. It completes `kits/jsys`, the kit most likely to be reused, because JSystem underlies many other GameCube and Wii games. It is also the one target with a mature aurora-based port, Dusklight, so the two approaches can be measured on the same game.

Work:

- **Kits:** the rest of `kits/jsys` (J3D, JPA, JFW) and of `kits/jaudio` (JAudio2). J3D's models compile at import into core models, through M6's retained path: shapes' display lists through `formats/gx`, envelopes as weighted skinning, joints from `J3DMtxBuffer`, and animated material values as instance values. JPA's particles are particle sets.
- **Port:**
  - Twilight Princess's game seam files: weather, the draw list, `m_Do_graphic`, `m_Do_ext`;
  - the depth query adapted for `GXPeekZ` callers;
  - copy-based effects as named passes;
  - the save seam: `m_Do_MemCard` replaced by `sl_save`, with export to original files;
  - Twilight Princess's RELs linked statically;
  - movies through `formats/thp`.

**Exit:**

- Port goldens match Dolphin.
- Behavior driven by depth queries matches the original in its replay tests.
- Seam audit counts are published.
- A comparison with Dusklight is published: lines of port code, decompilation files edited, CPU time per tick and per presented frame at 144 Hz and 360 Hz, GPU draw calls per frame, and snaps per hour of replay.

## M8: Enhancements, scene understanding and mods

- Temporal anti-aliasing and upscaling.
- Dynamic resolution with the temporal upscalers.
- HDR output.
- Post-processing Color and Effects stages ([rendering.md](rendering.md)).
- Distance and detail options: draw distance in both modes, far plane, level of detail, effect distance, distance fades and pop-in, fog ([rendering.md](rendering.md)).
- Distance fades and pop-in as one setting for every port, which turns off or moves out the distance at which objects, textures and effects fade in or appear. Both ports supply its hooks here, and `kits/mldev` supplies Xenoblade 2's in M10.
- Draw-class rule analysis and the symbol manifest for function hooks.
- Draw classes from the hardware model, kits, analysis and rule files ([capabilities.md](capabilities.md)).
- Extra views of a recorded frame: shadow maps, planar reflections, photo mode.
- Shadows, reflections and lights driven by draw classes.
- Mods ([decisions.md](decisions.md) D37): the loader and mod manager; data, script and native mods; sonarlib and kit services, events, and function hooks on every desktop platform.

**Exit:**

- Each enhancement has a golden at its declared tier.
- The frame-rate sweep, run with each enhancement on and off, shows that no enhancement changes simulation. Draw-and-update mode is the one declared exception.
- In both ports, shadows and reflections work with rule files and culling hooks only ([decisions.md](decisions.md) R19). No other game code is edited for them.
- One example mod of each kind runs in both ports. A mod that uses only sonarlib and kit services runs unchanged in both.
- A replay recorded with mods on replays identically on every private CI host.

## M9: Wii

Wii games draw through the same GPU pipeline as the GameCube, so `formats/gx`, classic materials and the oracle carry over unchanged. ([decisions.md](decisions.md) D22.)

**Entry criterion:** a matched Wii decompilation chosen as the target.

- Wii input profiles: Wii Remote with pointer and Nunchuk, Classic Controller.
- Memory: MEM1 and MEM2 arenas.
- The Wii's file, save and system-menu seams, measured on the target.
- Kits for the target's middleware, reusing the GameCube kits where it shares them.

**Exit:** set when the target is chosen and its seam is measured.

## M10: Switch

**Entry criterion:** a Switch target's platform and rendering code is matched and named. For Xenoblade Chronicles 2, that means the `ml::Dev*` devices and grlib's NVN users.

- `kits/sead`: a sead platform layer on sonarlib, for games built on sead.
- `kits/mldev`: the `ml::Dev*` devices and grlib, for Xenoblade 2. grlib's models become core models at import, recorded as instances with the same identity and merging as the GameCube kits ([decisions.md](decisions.md) D43). Its distance and detail hooks, the fades and pop-in that Xenoblade 2 shows among them, feed M8's settings ([rendering.md](rendering.md), Distance and detail).
- Programmable materials fed by offline Maxwell shader translation, or by rewritten shaders.
- The real-thread and fiber model.

**Exit:** set when the entry criterion is met and the seam is measured.

## Later test platforms and ports

Other decompilations serve as test content without becoming ports. Their FIFO logs join the oracle corpus, and their middleware tests kit design. Melee (HSD) is the first candidate, because it is fully matched and has a different middleware from both ports. A kit or port for it is built only when it tests something the first two do not.

Phantasy Star Online Episode I & II Plus becomes a port once its decompilation is matched: Ninja and Ginja's models compiled into core models through the retained path, MusyX through `kits/musyx`, and the GX calls its game files make converted to kits and seam files. pso-rewritten is the reference for its presentation and menus.
