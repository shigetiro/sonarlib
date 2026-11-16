# Roadmap

Each milestone has exit criteria that a test or a measurement can check. A milestone is done when its criteria pass, not when its code exists. Hosted CI is set up at the end of the project. Until then the criteria are checked on local runs: the gate every step passes ([How a step is built](#how-a-step-is-built)) and the budget build, `SONAR_PERF_BUDGETS=ON` ([validation.md](validation.md), Performance budgets). Criteria that need a game run with the developer's own copy, built and imported as a player would ([porting-model.md](porting-model.md)), so they stay local or on private runners.

The work of M0 to M5 that the first port needs is built and tested on Linux. Their criteria on Windows and macOS, and on the `gl` backend, which is not built yet, are still open.

## Active work

The work is in M6, the first port, built one step at a time ([M6's steps](#steps)):

- **Built:** steps 1 to 16p, in order; step 8 was dropped, and 16i and 16m after their prototypes. With 14g the port's build links no GX front end: `ac_port` links none, and the reference's front end is `ac_port_reference`'s alone ([their overview](steps/m6-14a-to-14g.md)). With 15a the pipeline list keeps the specialized pipelines, and a measured run draws by them ([its spec](steps/m6-15a.md)). With 15b the GPU sink draws below the render scale while the GPU misses the display's frame time and rises back as it can, by `sonar.video.dynamic_resolution`, off by default ([its spec](steps/m6-15b.md)). With 15c the town replay goes on to tick 38000, to the beach, and the port takes 24 goldens of the town along it ([its spec](steps/m6-15c.md)). With 16a a followed window draws at its own box, 1920 × 1079 at 1080p where it drew 2562 × 1440, and the title's demo there takes 90 to 105 µs less a frame, 28 to 38 % ([its spec](steps/m6-16a.md)). With 16b the material IR, its validation and its SPIR-V writer are built, every module accepted by spirv-val and drawn on NVIDIA and lavapipe; nothing draws with them yet ([its spec](steps/m6-16b.md)). With 16c each classic material is drawn, on every device that takes SPIR-V, by a vertex and a fragment shader of its own, lowered from its record, and every scene and golden is the general shader's byte for byte; the title demo's GPU time a frame does not scale with pixels fell from 32.6 µs to 24.2, but its time per million pixels only from 36.1 to 35.2 µs, against a target of 31.6 ([its spec](steps/m6-16c.md)). With 16d a wait on Linux sleeps to its deadline with no spin, and at 1000 fps at 2560 × 1369 the title's demo takes 22 % of a core where it took 33 %, the main thread 17 % where it took 31 %, its GPU time and uncapped rate unchanged ([its spec](steps/m6-16d.md)). With 16e, on SPIR-V, a pair's records and blend inputs are written once, at its first present, and each present blends them at its alpha by one compute dispatch, the same bytes as the CPU's blend; at 1000 fps at 2560 × 1369 the demo's threads take about 3 points of a core less, the GPU's frame 2 % less and uncapped 2 % more, while a present a tick costs about 10 % more ([its spec](steps/m6-16e.md)). With 16f the bound window's present draws the present in one command buffer, its main pass straight into the window's image where that shows the target pixel for pixel, the main target in the window's format and the first clear as the pass's load op; at 2560 × 1369 the demo runs about 6000 fps uncapped where it ran 4440, past 16g's target of 5000, the GPU's frame there 124 µs where it was 163, and at 1000 fps its threads take 15.1 to 15.6 % of a core where they took 16.7 to 16.9, half a point short of 16f's target; lavapipe runs 15 % faster ([its spec](steps/m6-16f.md)). With 16g every read nothing moves samples at the level the device takes from its coordinate, in the native shaders and the general shader alike, and no pixel changes. At 1000 fps at 2560 × 1369 the GPU's frame takes 109 to 113 µs where it took 118 to 120, 10 µs short of the group's 100, and uncapped runs 11 to 15 % faster ([its spec](steps/m6-16g.md)). With 16h emu64's kit keeps the lists a game builds each tick and finds them again by their commands, and Animal Crossing's port hashes frames only in the runs that read the hash. The game's thread runs 17 to 24 % fewer instructions a frame, but its share of a core and every thread's stay within their spread, and the measured run compiles about 27 lists a tick where it compiled 230 ([its spec](steps/m6-16h.md)). With 16j a present binds the blend's motion buffers only with motion vectors on, draws a pair's first present at alpha 1 without them on the CPU's path, drains the window's events near a partition's deadline, and decomposes the cameras once a pair. At 1000 fps the present's thread runs about 4 % fewer instructions a present; with interpolation off at 640 × 480 the GPU's frame takes 51 to 60 µs where it took 71 to 72 ([its spec](steps/m6-16j.md)). With 16k emu64's kit hashes a texture's texels no more each frame where a setup's conversion or a static range keeps their hash, and the mix resamples four outputs at a time. The game's thread runs 4 to 10 % fewer instructions a tick and the mix about a third fewer, 0.14 to 0.35 points of a core less at either rate, and the town replay runs 21 % fewer instructions ([its spec](steps/m6-16k.md)). With 16l a tick's latch draws the main pass again only where it lets go of the pass's frames, so a window's replay or recording costs what play costs: in the town walk's replay at 1000 fps every thread takes 12.6 to 13.2 % of a core where it took 14.4 to 14.7, and lavapipe there runs 143 fps where it ran 87; play, which does not latch, is unchanged ([its spec](steps/m6-16l.md)). With 16n emu64's kit marks its opaque draws order-independent, and core groups a run of them by material and textures in the order of their first draws: in the town walk played at 1000 fps every thread takes 13.8 % of a core where it took 14.7 and 15.3, the present's thread 8.0 where it took 9.4 and 9.6, with about 39 % fewer calls and half the texture binds, and the GPU's frame takes 5 % fewer cycles; in the title's demo the binds fall as much, but every thread's share of a core and the GPU's frame stay where they were ([its spec](steps/m6-16n.md)). With 16o the values a native fragment shader computes from its draw's words alone are computed once a vertex: in the town walk played at 1000 fps the GPU's frame takes 19 % fewer cycles, 96.8 µs where it took 117.9 ([its spec](steps/m6-16o.md)). With 16p a native fragment shader draws its material in floats from 0 to 1, GX's 8-bit steps kept as the Exact tier's by `sonar.video.exact_materials`: in the town walk played at 1000 fps the GPU's frame takes 17 % fewer cycles, 80.9 µs where it took 95.3, with 64 % fewer instructions issued; uncapped the town runs 6436 fps where it ran 5336, and lavapipe 315 where it ran 163 ([its spec](steps/m6-16p.md)).
- **Found after 15c:** the GPU still interprets every classic material, one general shader running GX's TEV and lighting units for every pixel and vertex, and a followed window drew past its size. 16a made a followed window's target its box; 16b, 16c and 16s to 16u replace the interpreter with shaders compiled for each material and delete it ([their overview](steps/m6-native-renderer.md)). Their target for a player's window: at 2560 × 1369 and 120 fps, the port's own share of the GPU at most 5 %, by the GPU's timestamps on the port's command buffers, about 2.2 % after 16a ([the targets](steps/m6-native-renderer.md#the-targets)).
- **Found after 16c:** most of a frame's cost is outside the shaders. A wait spun the last 200 µs before its deadline, each present redoes work that changes once a tick, and the GPU's frame is drawn as the console's was. On the reference host at 2560 × 1369, the title's demo ran 3012 fps uncapped, and at 1000 fps took 34 % of a core and 166 µs of the GPU a frame. 16d's spec found uncapped bound by the GPU's queue, not by the CPU and the GPU taking turns as the overview first read it. 16d to 16h cut that cost ([their overview](steps/m6-16d-to-16h.md)), to at least 5000 fps uncapped, and at 1000 fps at most 15 % of a core and 100 µs a frame ([the targets](steps/m6-16d-to-16h.md#the-targets)).
- **Found after 16h:** two of the frame's cost's targets are missed. Offscreen at 1000 fps at 2559 × 1350 every thread takes 17.0 % of a core, the present's thread 105 µs a present, and the GPU's frame 109 to 113 µs. Of a present, encoding its draws takes 44 µs, most of it SDL_GPU's descriptor sets and the driver's binds after 28 pipeline and 114 texture binds; the blend's compute dispatch takes 10, the events and the resolve 10, and acquiring, submitting and beginning the pass 31, inside SDL_GPU and the driver. The threads that run once a tick take about 5 % of a core at any rate, more than half of the 9.4 % at 120 fps, and emu64's replay is about half the game's thread. 16i to 16k cut those ([their overview](steps/m6-16i-to-16k.md)). 16i was dropped after its prototype: binding a view's textures once cut the present's thread by about 2 points of a core at 1000 fps, but took the GPU's frame about 10 µs higher ([Step 16i](steps/m6-16i.md)).
- **Found after 16k:** both targets are still missed. Offscreen at 1000 fps every thread takes 15.8 to 16.0 % of a core, the present's thread 101 to 103 µs a present, and the GPU's frame about 207 thousand of its cycles: 124 to 125 µs at the 1650 to 1680 MHz the driver picked, where the same work read 106 to 115 at 1800 to 1950 after 16j. Of a present, encoding its draws takes 48 µs, 36 of it SDL_GPU's descriptor sets and the driver's binds after 30 pipeline and 122 texture binds; acquiring, submitting and beginning the pass take 28, and the blend's dispatch 9. The GPU's one measured cut is the dispatch and the main pass's wait on it, about 8 µs. A walk through a town, from a player's save, replayed with a window, found the main pass drawn again at about every tick's latch, which a latch that lets go of no frame does not need: about 1 point of a core at 1000 fps by a prototype, in replays and recordings alone, as play does not latch. Played, the walk binds textures at about three of four calls and a pipeline at one of five, emu64 marking no draw order-independent. 16l to 16r cut what can be cut within SDL_GPU ([their overview](steps/m6-16l-to-16r.md)).
- **Next:** 16q, no compute pass at a present; then 16r, a replay skipped where its inputs repeat ([their overview](steps/m6-16l-to-16r.md#the-steps)); then 16s to 16u, the rest of the native renderer; then 17a, the town's identity and marks, and 17b, the town against Dolphin. Each is specified before it starts ([How a step is built](#how-a-step-is-built), [their survey](steps/m6-presentation.md)).

M6's other work and its exit are under [M6](#m6-first-port-animal-crossing).

## Order of risk

The order puts the riskiest unknowns first:

1. **Can a native material model reproduce TEV content exactly?** Answered by M3's FIFO-log oracle, before any port exists.
2. **Does interpolation hold up on real game content?** Answered by M4 on synthetic scenes, then by the first port.
3. **How much port work do 64-bit and endianness need?** Answered by the first port. It may start as a 32-bit build.
4. **Do compiled middleware models draw exactly what the middleware drew?** Answered by M6's emu64 differential test, before any merging ([decisions.md](decisions.md) D43, R21).

## How a step is built

A milestone with a step table is built one step at a time, by a person or an agent, the same way each time:

- **Spec first.** A step's spec is its row and the text its row points to. The text is a file of its own in [steps/](steps/README.md), which the row links to, written in a document change of its own before the step starts. It names the files the step adds or changes, the public declarations as they will be written, what each does, the tests by name and tier with their cases, what the step leaves out, and the documents that change with it. A step is not started while any of these is open.
- **Only the spec.** A step builds what its spec names and nothing else: no other API, option, file, test, fallback or generalization, and no change outside its files beyond the calls that use what it adds. Anything else worth doing is written down for a later step.
- **A gap stops the step.** Where the spec is silent, or the code it builds on is not as the spec says, the step stops until the spec is settled in its own document, and goes on from the settled text. A guess is never built.
- **Done is proved.** The step's proof passes along with every earlier test: `check-tests` on the `dev` preset (`cmake --preset dev`, `cmake --build --preset dev --target check-tests`); also on `gpu` when the step changes GPU code, and on `asan-gpu` when it changes the GPU sink or device; a `ci-clang` build without warnings; and `clang-format` leaving its files as they are. A frame hash or golden changes only where the spec says it will, and each change is looked at before it is committed.
- **Reviewed against the spec.** Before a commit, the diff is read against the spec: what the spec does not ask for comes out, and what it asks for and is missing goes in.
- **Docs follow the code.** In the same commit, the documents describe what the step built as it is, not as planned.
- **Marked done.** Once the step's commit is in, a document change of its own marks its row done and has [Active work](#active-work) name the step after it.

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
- `gx-frontend`, the transitional GX front end: scaffolding for the tests and for a port's first boot; a finished port's build links none ([decisions.md](decisions.md) D20).
- `tools/capture` for FIFO logs; `tools/import`, the import framework.
- Classic materials on the GPU: a general shader that draws any of them. M6's steps 16b, 16c and 16s to 16u replace it with each material's own shaders, and it is their oracle until 16u deletes it ([decisions.md](decisions.md) D47).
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

- **Build:** the bring-your-own build ([porting-model.md](porting-model.md)): disc verification for the supported revisions, `formats/disc`, extraction of the data linked into the executable, and import. `foresta.rel` linked statically.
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

M6 is built in the order of this table, from the top, each step as [How a step is built](#how-a-step-is-built) says, and the next starts once its proof passes. Correctness comes before speed: merging starts only when Dolphin goldens exist, so each merging step is proved by leaving them, the frame hash and the pixels unchanged.

| Step | Work | Proof |
|---|---|---|
| 1 (done) | `kits/emu64`'s materials: one object takes emu64's state commands and gives each draw a cached material, its combiner values and its textures | `kit_emu64` and `core_material_cache` |
| [2a](steps/m6-2a.md) (done) | Rigid skinning on the GPU sink: one joint a vertex | `gpu_render`: skinned meshes read back as the same vertices drawn rigidly by each joint, at both ticks and blended, batched, lit and with motion vectors |
| [2b](steps/m6-2b.md) (done) | Models and instances in core | `core_render`: an instance gives the draws its sections give recorded one by one, and its draws match across ticks in any recording order |
| [2c](steps/m6-2c.md) (done) | A material's depth offset | `gpu_render`: an offset decides the depth test between equal depths |
| [2d](steps/m6-2d.md) (done) | Normal matrices | `gpu_render`: a draw lit through a normal matrix unlike its transform's equals the CPU's lighting through that matrix |
| [3](steps/m6-3.md) (done) | emu64's draw state: tiles from the tile commands, N64 texels, texture matrices and generators, decal offsets | `kit_emu64`, against emu64's handlers worked by hand |
| [4a](steps/m6-4a.md) (done) | emu64's compiler: a display list into a program of operations and models | `kit_emu64` on hand-built lists, against emu64's handlers worked by hand |
| [4b](steps/m6-4b.md) (done) | emu64's replay: a task run through programs, giving instances, CPU draws, rectangles and views | `kit_emu64` on hand-built lists, against emu64's load-time math worked by hand |
| [5](steps/m6-5.md) (done) | emu64's recorder: each frame's lists as instances, transforms, normal matrices, lights, views and frame meshes | `kit_emu64` on the null sink: a scene at two ticks keeps every identity and snaps nothing, its lighting equals emu64's, and its frame hash is fixed |
| [6a](steps/m6-6a.md) (done) | emu64's entry points on the kit: a task recorded into a frame, static ranges, writes, refreshes, forgotten owners and stats | `kit_emu64` on the null sink |
| [6b](steps/m6-6b.md) (done) | Packages: `tools/schema`'s converters, `tools/import`'s framework, and packages mounted through `fs` | Synthetic tests: a schema's structures converted and widened field by field, an import repeated to the same package bytes, a package mounted, read and refused at another importer version |
| [6c](steps/m6-6c.md) (done) | Animal Crossing's importer, for the data Town's first frame loads | An import from a verified disc twice gives the same packages, and each converted structure equals the disc's read in the console's byte order, field by field |
| [6d](steps/m6-6d.md) (done) | `kits/vi` and `kits/pad`: the SDK's video and pad libraries on the runtime's retrace clock and `input`, for any GameCube port | `kit_vi` and `kit_pad` in deterministic mode: retrace waits, counts and callbacks at each virtual retrace, reads sampled at their deadlines, the motor reaching rumble |
| [6e](steps/m6-6e.md) (done) | Time while every game thread waits: in deterministic mode, retraces and ticks go on while the tick thread is blocked in `os` and no other game thread can run | `runtime_os`: a tick thread asleep across retraces sees them fire, ticks begin and its sleep end at its time, in one order run after run |
| [6f](steps/m6-6f.md) (done) | The port's program to play's first frame: its 64-bit edits on that path, the glue, the SDK's GX units on a discarded sink, and the loop, with emu64's entry points doing nothing | Headless and deterministic, the program reaches play's first frame and prints the same counts run after run |
| [6g](steps/m6-6g.md) (done) | emu64 on the kit: the glue behind emu64's entry points, owners and markers | Town's first frame, headless, with a frame hash fixed across runs |
| [6h](steps/m6-6h.md) (done) | The GX seam: the SDK's GX units feeding the GX front end for the files `seam-policy.toml` lists; `tools/seam-audit` | Their draws recorded beside the kit's, the frame hash fixed; the seam audit's first counts |
| [6i](steps/m6-6i.md) (done) | Frame captures: a submitted frame flattened into triangles with their evaluated vertices, materials and textures by content, and two captures compared | Synthetic tests: a skinned, lit, generated draw agrees with the same triangles baked, a difference is named by triangle, vertex and field, and the GX front end agrees with the same scene recorded natively |
| [6j](steps/m6-6j.md) (done) | The emu64 differential test | The kit and the original emu64 through the GX front end agree at each tick the test runs |
| [6k](steps/m6-6k.md) (done) | A window: retraces on time in normal mode while the tick thread waits in `os`, the game's main on a game thread of its own, and `ac_port --window` | `runtime_os` in normal mode; `ac_port_play` unchanged; `ac_port_window` on a headless window |
| [6l](steps/m6-6l.md) (done) | The game's sound: jaudio_NES's sequenced engine on the host in every run, from an `audiorom.img` whose banks `kits/jaudio` lays out for the host at import | The kit's and the mix statistics' unit tests; the import test field by field; headless, the sound's counts and hash the same run after run; `ac_port_window` hears the title's music; the AI/DSP glue's tests unchanged |
| [6m](steps/m6-6m.md) (done) | The boot jingle: JAudio1's banks and wave sets (IBNK, WSYS), which other GameCube games share, converted by sonarlib | The jingle's converted structures equal the console's field by field; `--window` plays it at boot |
| [6n](steps/m6-6n.md) (done) | The first port goldens: `sl-capture` runs Dolphin on the player's disc and compares, `sonar/goldens.h` writes a port's frames for scenes keyed by the game's state, and the fade's byte order is the console's | `ac_port_goldens`: the logo's fade-in, hold and fade-out and the title demo to play's 80th frame against Dolphin at 1x with enhancements off, every scene within 0.44%; `tools_capture`, `gpu_goldens` |
| [7a](steps/m6-7a.md) (done) | Draw counts in `sl_render_stats`: the draws, draw calls, bindings and uniform pushes the GPU sink encodes at each present | `gpu_render` against counts worked by hand: in order and batched, past a push's instances, indexed, textured, skinned in two views, two passes, a present repeated and the 2D layer without a window; `core_render` on the null sink; `gpu_window` for the 2D layer in a window; `gpu_render_budget` prints and checks them; every frame hash, pixel and golden unchanged |
| [7b](steps/m6-7b.md) (done) | The port's measured run: CPU time per tick and per present with the counts, and a run whose every frame the console's emu64 draws through the GX front end, in the same build | Both deterministic, their counts the same run after run; the reference run passes the goldens; the first numbers, the baseline for 7c to 7g, in the port's notes |
| [7c](steps/m6-7c.md) (done) | Shared mesh buffers: retained meshes of one stride and index size in shared device buffers, drawn from their base vertex | The frame hash, the goldens and a GPU readback unchanged; `buffer_binds` fall. `gpu_render_budget` and 7b's runs measured against the step before and against the GX front end drawing the original emu64, in the same build |
| [7d](steps/m6-7d.md) (done) | Per-draw values in storage buffers: transforms, colors, combiner values and texture matrices, read by instance | As 7c; `uniform_pushes` fall |
| [7e](steps/m6-7e.md) (done) | Presents in flight and GPU time: at most three presents the GPU has not finished, the preparation's copies in one submit, and measured runs timing each present's GPU work | As 7c, with each present's GPU time; the kit's preparation measured against 7c's and 7d's |
| [7f](steps/m6-7f.md) (done) | The combiner's GPU cost: its fragment shader reads no array at an index known only when it runs, so the stages' values stay in registers | As 7c; the measured runs' GPU time falls |
| [7g](steps/m6-7g.md) (done) | Indirect draws: neighbors with one pipeline and textures, in recorded order or batched, drawn by one indirect call | As 7c; `draw_calls` fall |
| [7h](steps/m6-7h.md) (done) | Uploads in the present's command buffer: new textures and meshes staged, and copied at the start of the next command buffer through one kept transfer buffer | As 7c; the kit's longest tick in the measured runs falls |
| [8](steps/m6-8.md) (dropped) | Compiling at import: the static lists compiled into the imported data | Dropped after 7h: the lists compile at first use |
| [9a](steps/m6-9a.md) (done) | A frame's time at its submit, and measured runs at a display's rate: each frame presented at each of the display's times in its tick, at the clock's alpha, with the presents, holds, late and dropped frames and the snaps by cause counted | `core_render` and `gpu_measure`; `ac_port_measure` at 144 Hz and 360 Hz with no present held or backward and the simulation unchanged; the snaps' first numbers, the baseline for 9b, in the port's notes |
| [9b](steps/m6-9b.md) (done) | Animal Crossing's identity and marks: parts, owners inside an actor's owner, for what one actor draws many of (the weather's particles, the effects, the field's blocks, the bg items, the logo's layers); owners for the actors in the game's static tables; texture matrices in their owner's ids; `sl_owner_snap`; wraps, first moves and scene changes marked; a snap distance for the transforms that place draws in perspective views; and `--window` at the clock's alpha | Zero unexplained snaps in the measured runs at no rate, 144 Hz and 360 Hz, with nothing unowned or stray; the goldens unchanged |
| [10a](steps/m6-10a.md) (done) | The player's platform: the window system routes the overlay's input, settings that persist for the window's mode and pacing, the volume and rumble strength, F11 and Alt+Return, and `--window` with the player's directories, a settings file, `--set` and the overlay on F1 | `core_window`, `core_audio_device` and input's cases on the dummy drivers; `gpu_render`'s pipeline list written while the sink runs; `ac_port_window`'s settings round trip, unchanged settings, pipeline list, bad assignments and broken file; the goldens unchanged |
| [10b](steps/m6-10b.md) (done) | Card files in the console's bytes: `kits/card`'s views, which give the game a file in the host's layout, and the sl-schema converters they are written with | `kit_card` on a view worked by hand; `tools_schema` against bytes worked by hand; the port unchanged |
| [10c](steps/m6-10c.md) (done) | Animal Crossing's saves: its card code kept, a card in each slot by setting in the player's saves, views of its files that carry their checksums, and its banners | Each of its files converted both ways equals the console's bytes field by field, its checksums valid in both; headless runs and the goldens unchanged |
| [10d](steps/m6-10d.md) (done) | Moving saves between the port and Dolphin: `sl-card` and a store API in `kits/card`, for GCI files and card images | A Dolphin card image and GCI folder imported and their files extracted byte for byte; images exported from the port valid in Dolphin with the same files; an export of an export the same bytes |
| [11a](steps/m6-11a.md) (done) | The port's known faults: jaudio's DVD queue, two display lists that end in the next list, the field's part ids, `forest_1st.arc`'s other message tables, `forest_2nd.arc`'s `fgnpcdata.bin` and its house walls and floors | A new game to tick 24000 with nothing refused or stray, and the title left idle to tick 7200; the tables, `fgnpcdata.bin` and the 71 walls and 71 floors checked against the disc; a package of the old importer refused; the goldens unchanged |
| [11b](steps/m6-11b.md) (done) | Replay scripts and the town replay, headless: `sl-replay`, which builds a recording from a script of a controller's presses and moves, the profiles' control names, and the port's `--replay` | `tools_replay` against recordings worked by hand and replayed through the input module; the town replay, a new game from the title's Start into the town, the same line twice and with `--validate`, with nothing refused or stray; the goldens unchanged |
| [11c](steps/m6-11c.md) (done) | Deterministic windows: virtual time paced by the host clock, frames timed on the runtime's clock, and the port's `--replay` under `--window`, deterministic and paced unless `--unpaced` | `core_runtime`'s paced cases on a host clock of the test's own; the town replay in `--window` offscreen, unpaced, to the headless replay's lines; a short replay paced, to its headless line in no less than its ticks' time; the goldens unchanged |
| [11d](steps/m6-11d.md) (done) | Recording live input: a device script for tests, the port's `--record` under `--window`, recordings that carry their start (the program, the packages, the calendar, the settings, the port's data), settings changed with their tick, and the clock offset changed at a tick | A recording made in `--window` offscreen from a device script replays headless and in `--window` to the recording run's line; settings changed during it apply at their ticks in the replay |
| [11e](steps/m6-11e.md) (done) | Saves in replays: recordings that carry the saves, replays on a memory store seeded from them, a recording that ends when the window closes, the card's busy result as a dispatch point, and the port's save faults (`famicom.arc`'s icon headers, the town file's palette over-read) | A town saved in `--window` loads after a restart; the save's recording replays headless to the same line and the same card files |
| [11f](steps/m6-11f.md) (done) | Interpolation off: `sonar.video.interpolation`, a library setting that turns a window's interpolation off, and `sl_window_alpha`, a port's alpha by the setting | With the setting off, a window presents each frame once, at alpha 1, bit-identical to the frame, and nothing between; the title replay in a window with the setting off gives its headless line |
| [11g](steps/m6-11g.md) (done) | State hashes and dumps: `sl_state_add` and a hash of the registered state at each tick boundary, the port's registrations, `--state-hashes`, `--dump`, `--dump-tick` and a symbol manifest, and `--measure` with `--replay` | The town replay's state hashes the same headless, in a window uncapped and with interpolation off, and over its first 3000 ticks measured at 144 Hz and 360 Hz; a planted change found at its tick and named by its variable |
| [12a](steps/m6-12a.md) (done) | The window followed: the main target's aspect and render scale following the bound window live, through resizes, drags, fullscreen and pixel density; `sonar.video.widescreen`, the off switch back to the original 4:3, and `sonar.video.render_scale`; `sl_window_set_size`; the port's `--resize` | A virtual window and an offscreen SDL window resized between 4:3, 16:9 and 21:9, the main target following from the next present; the town replay in a window resized between them, its replay line and state hashes (11g) the headless run's; the goldens unchanged |
| [12b](steps/m6-12b.md) (done) | The 3D views widened: kits' anchors for their views, the port's for HUD it draws in 3D views, and the widescreen goldens | Goldens at 16:9 and 21:9; with widescreen off in a 16:9 window, the 1x goldens' frames; the 1x goldens' frames unchanged |
| [12c](steps/m6-12c.md) (done) | The culling hook ([decisions.md](decisions.md) D40): `sl_render_widening`, the display's widening for draw code; what the game culls at the sides of its 4:3 frame drawn out to a wider display's edges, by the emu64 kit's `G_CULLDL` and the port's actor and bg item culls, with the game's own cull results unchanged | The widening by the bound window and by the aspect asked, and a culled list drawn by it; the town replay in a window resized between 16:9, 4:3 and 21:9, its state hashes and what its simulation printed the headless run's, with more drawn at 21:9; the goldens unchanged |
| [12d](steps/m6-12d.md) (done) | The 2D's place and scale, in the library for any game: `SL_VIEW_2D`, the mark of a view of a game's menus, text and HUD; row anchors; the UI scale and the ultrawide safe area, placed again as the window changes; `sonar.video.ui_scale` and `sonar.video.safe_area` | The places by anchor, safe area and scale against numbers worked by hand, and as pixels at 21:9 with the safe area at 16:9 and at the display, at two UI scales; a bound window's settings and resize taken from the next present; views without the mark, and the port's goldens and hashes, unchanged |
| [12e](steps/m6-12e.md) (done) | The 2D marked: the emu64 kit's flag and anchors for its middleware's 2D, by a rule that needs nothing from a port; a fade that covers the display; and Animal Crossing's marks for its clock, its dialogue and its item-name bubble | The kit's views, flags and anchors under each mark, on lists made for them; the port's goldens as they are, and a run at 21:9 at a UI scale of 50: its frames the 21:9 run's in size, and the 2D in them changed; by eye once |
| [12f](steps/m6-12f.md) (done) | The picture's settings and supersampling, in the library for any game: every upscaler and anti-aliasing mode of the post chain switched at runtime from the settings menus, by `sonar.video.antialiasing`, `sonar.video.upscale`, `sonar.video.sharpen` and `sonar.video.sharpness`; `sonar.video.supersampling`, the game drawn at a multiple of the window's resolution and averaged down; and a goldens run's window pictures | The scale a window asks for against numbers worked by hand; a bound window's picture by its settings, byte for byte the chain's set by call; a golden of one scene's window picture in each mode, supersampling's among them; the port's frames unchanged with the chain on, its window pictures changed and the same from run to run; the title replay in a window with every setting on, its state hashes the headless run's |
| [12g](steps/m6-12g.md) (done) | Samples at runtime: the main target's MSAA changed while a game runs, by `sonar.video.msaa` and by a call | A golden of 12f's scene at each count; a change between two presents with no frame lost; the port's frames and hashes unchanged with it off |
| [13](steps/m6-13.md) (done) | Specialized shaders, in the library for any game: each classic material drawn by a fragment shader made for it from the general shader's own SPIR-V, compiled in the background while the general shader draws; `sonar.video.specialized_shaders`, a call for a host without a window, and a wait for runs that must repeat | Each synthetic scene and a frame of varied materials drawn both ways, byte for byte; the background, the switch and a change of samples under a game thread; the port's goldens drawn by the specialized shaders, and a run with them off byte for byte |
| [14a](steps/m6-14a.md) (done) | The reference's own program: the console's emu64 and the second GX front end in `ac_port_reference`, a test program of the same build, and `ac_port` refusing `--diff` and `--reference`; the seam audit's kinds `reference`, `types` and `unsupported` | The differential test, the reference's goldens and its measured runs on `ac_port_reference`, as they were; `ac_port_reference` without a flag giving `ac_port`'s play line; the audit at `transitional 8 calls 223`, and a call in a `types` file failing it |
| [14b](steps/m6-14b.md) (done) | `m_play`'s EFB copies through the emu64 kit: a display list the game builds decoded through `formats/gx`, its copy the library's, the whole display's on a wider one; the port's FIFO save flushed as the SDK's; the audit's `list` kind | The copy decode against values worked by hand; the kit's copies, targets and refusals on lists made for them; a copy past the frame's sides byte for byte on lavapipe; the differential test over the town replay to its name keyboard, the copies compared; the audit at `transitional 7 calls 217 list 1` |
| [14c](steps/m6-14c.md) (done) | J2D through `kits/jsys`, for any JSystem game: its port, orthographic projection, quads and lines as core's views and frame meshes, `J2DGrafContext` and `J2DOrthoGraph` substituted by a seam file; a quad that fills the frame stretched across a wider display, the fader among them | The kit's views, meshes, materials and marks against values worked by hand, the fader's own port stretched; the fade's goldens, the port's frames byte for byte those before; the audit at `transitional 5` |
| [14d](steps/m6-14d.md) (done) | A dropped frame's copies, in core for any game: a frame that holds copies and that no present shows is drawn once, unpresented, at the present that blends from it or the submit that replaces it, so the targets its copies fill hold what the console's did; `frames_drawn_unpresented` | The rule's counts on the null sink, on one thread and two; a frame with a copy replaced once and replaced at a submit, on lavapipe, the next frame drawn from the copy byte for byte as with both presented, and through a virtual window behind a game thread; the town replay's name keyboard from a capture that skips its copy's frame, its background the train |
| [14e](steps/m6-14e.md) (done) | `JUTResFont` through `kits/jsys`, for any JSystem game: glyphs on a GX-encoded page drawn under J2D's port in the font's two colors, many glyphs one draw, a run closed before anything else records into the frame; `JUTResFont.cpp` substituted by a seam file | The kit's glyphs, runs, material and refusals against values worked by hand; the kit's text on the GPU against values worked by hand, both forms of `setGX`; the text test mode reports over the logo, once by hand against Dolphin's; the audit at `transitional 4`; the goldens, the run lines and the state hashes unchanged |
| [14f](steps/m6-14f.md) (done) | Data that looks like a pointer, in the library for any game: a word whose bits are equal in two dumps from two processes, pointing into one dump's image, arenas or stacks and into nothing in the other, compared as data when the other holds that place at another address | Synthetic dumps at two layouts compare such words equal from either side, into the image, an arena and a stack; one process, a missing counterpart and unequal bits still differ; the port's real dumps with an image address planted in both compare equal |
| [14g](steps/m6-14g.md) (done) | The frame without the front end: the frame's clear as a `kits/jsys` view at the EFB format's precision, for any JSystem game; `JFWDisplay`, `JUTVideo`, `JUTGraphFifo` and `shutdown.c` substituted by seam files, the GX the console's emu64 draws under kept for the reference program; `ac_port` links no `gx-frontend`, and bytes outside a display list are errors | The kit's clear against values worked by hand; the goldens, the differential test, the state hashes and the run lines' frame hashes unchanged; no front end symbol in `ac_port`, and `gx-errors 0`; the audit at `transitional 0 calls 0`, its counts published |
| [15a](steps/m6-15a.md) (done) | Specialized pipelines in the pipeline list: kept from run to run and made in the background from the start, once specialized shaders are on, so a later start draws with them from its first frames | A second start making its specialized pipelines from the list before a scene asks; a record that names no valid specialization refused; a measured run drawn by the specialized shaders within its budgets |
| [15b](steps/m6-15b.md) (done) | Dynamic resolution: a draw scale between whole numbers, up to the render scale, and a controller that holds the display's frame time by lowering it and raises it back as the GPU can, on GPU times that fences measure; `sonar.video.dynamic_resolution`, off by default | The controller against reports of the test's own; a scale between whole numbers drawn where hand-worked numbers put it, copies and the window's box unchanged; a measured run that lowers and holds its target, counted in presents; with it off, every picture as today |
| [15c](steps/m6-15c.md) (done) | The town replay to tick 38000, through the player's house, Nook's job, two trees, the river and the cliffs to the beach; the port's `--goldens` with `--replay`, and keys that place a frame in the run and the town; the replay's date kept | The town's 24 scenes along the replay, ended by their rule; the off switch giving the 1x frames byte for byte, and the UI scale reaching the 2D alone; the first 24000 ticks' state hashes unchanged |
| [16a](steps/m6-16a.md) (done) | Follow mode exact: with the render scale at 0, a followed window's target is the window's box, or with supersampling a whole multiple of it, its copies, dynamic resolution and present through 15b's mapping | Targets worked by hand; the box byte for byte the target at 1:1; every whole-scale target, picture and golden unchanged; the title demo's GPU time at 1080p before and after, published |
| [16b](steps/m6-16b.md) (done) | The material IR and its SPIR-V writer: a generic, typed IR in SSA form, its validation, and SPIR-V written from it directly with SPIRV-Headers' opcodes, no shader compiler shipped | Hand-written programs for every operation, valid under `spirv-val` and drawn on lavapipe and NVIDIA, their pixels against values worked by hand |
| [16c](steps/m6-16c.md) (done) | Classic materials native on SPIR-V: each lowered at its first pipeline's make, from the record kept when it is made, to a vertex and a fragment shader of its own, reading, passing and sampling only what it uses, the values a game animates kept in the records | Every synthetic scene, golden and port golden byte for byte as the general shader draws it; the title demo's GPU time per million pixels at most 31.6 µs on the reference host, or the group stops for a look written down |
| [16d](steps/m6-16d.md) (done) | The waits: first the group's baseline, with lavapipe's figure and Dolphin's; then, on Linux, each wait slept to its deadline on `CLOCK_MONOTONIC` at a timer slack of 1 ns, with no spin | At 1000 fps at 2560 × 1369 on the reference host, the CPU at least 10 points of a core lower; a wait's CPU at most 20 µs; every golden, frame hash, state hash and replay line unchanged |
| [16e](steps/m6-16e.md) (done) | The blend on the GPU, the records once a tick: a pair's records, blend inputs and pairings written and uploaded once, at its first present, and blended at each present's alpha by one compute dispatch into the buffer the draws read, the rotation's blend made the same on the CPU, the GPU and every host ([decisions.md](decisions.md) D32) | At 1000 fps at 2560 × 1369, the CPU at least 2 points of a core lower, the GPU not higher, uncapped not lower; the GPU's records and transforms byte for byte the CPU's at every alpha; every golden and hash unchanged, and zero unexplained snaps |
| [16f](steps/m6-16f.md) (done) | The frame's passes: a present in one command buffer, its main pass drawn by the window's present straight into the bound window's image where the image shows the target pixel for pixel, the main target in the window's format, and the first clear as the pass's load op | At 1000 fps at 2560 × 1369, the CPU at most 15 % of a core; every scene, golden and port golden byte for byte, with the post chain, supersampling and MSAA on and off; the GPU's time a frame falling by the prototypes' saving |
| [16g](steps/m6-16g.md) (done) | Sampling: every read no indirect offset, wrap or added coordinate moves sampled implicitly, at the level the device takes from its coordinate, in the native shaders and the general shader alike, and every read of a draw with a bias beyond ±2 by gradients, as before; early depth and opaque order measured and dropped | At 1000 fps at 2560 × 1369, the GPU's frame falling by the prototype's saving, and what it reached against 100 µs published; uncapped at least 5000 fps; every scene, golden and port golden byte for byte |
| [16h](steps/m6-16h.md) (done) | The tick's repeated work: the kit's share of a tick timed first; then the lists a game builds each tick kept by emu64's kit and found again by their content, and the frame hash only in the runs that read it; a texture's hash remembered by its address measured and dropped | Offscreen at 120 and 1000 fps, the game's thread's and every thread's share of a core before and after; the measured run's game time and compiles a tick published before and after; the differential test, every golden and every hash unchanged |
| [16i](steps/m6-16i.md) (dropped) | The draws' bindings: draws that differ only in their textures bound once and merged into one call; order-independent draws kept in runs by pipeline | Dropped after its prototype: a view's textures bound once took the GPU's frame about 10 µs higher |
| [16j](steps/m6-16j.md) (done) | The present's own work: the blend's dispatch without the motion buffers nothing reads, a pair's first present at alpha 1 without motion vectors drawn without the dispatch, the window's events drained near a partition's deadline, and the cameras decomposed once a pair; the blend in the vertex stage measured and dropped | Offscreen at 120 and 1000 fps, the present's thread and every thread lower by the prototype's saving; with interpolation off at 640 x 480, the present's thread and the GPU's frame lower; the GPU's frame at 1000 fps not higher, lavapipe not lower; the blended transforms byte for byte the CPU's at every alpha; every pixel and hash unchanged, zero unexplained snaps |
| [16k](steps/m6-16k.md) (done) | The tick's work: the texels' hash kept from a setup's conversion and for a static range until written, so emu64's textures are hashed no more each frame; the replay's capture order kept by the program, its scratch grown only, and a kept list compared by its bytes first; the output resampler four outputs at a time; the submit's checks in every run, and a replay skipped where it repeats, weighed and dropped | Offscreen at 120 and 1000 fps, the game's thread, the mix and every thread lower by the prototype's saving; the town replay's instructions lower; the differential test, every golden and every hash unchanged, the sound hash and the validating run's line among them |
| [16l](steps/m6-16l.md) (done) | No main pass drawn again at a latch that keeps the pair: the sink draws what it owes at a tick's latch only when the latch moves the presenter's pair, a submit having run since the last present, so a window's replay or recording costs what play costs | Offscreen in the town walk's replay at 120 and 1000 fps, the latch's thread and every thread not higher, and lower at 1000 fps by about the prototype's saving, with no command buffer of the latch's thread's on the GPU; lavapipe not lower; every pixel and hash unchanged |
| [16m](steps/m6-16m.md) (dropped) | The draws' textures by a pushed slot: a view's textures bound once in a table of at most 16, each call's slots in it pushed as a uniform, so a native fragment shader chooses its textures by a value the same for every pixel of the call | Dropped after its prototype: the slots' pushes took the present's thread about 2 points of a core higher at 1000 fps, and lavapipe ran a third slower |
| [16n](steps/m6-16n.md) (done) | emu64's opaque draws in any order: the kit marks opaque triangle draws that test depth `LESS` and write it and color, not alpha, and are no decal, order-independent, an instance's sections as its draws, and core orders a run of them by material and textures, the groups in the order of their first draws, then by state | Offscreen in the town walk played at 120 and 1000 fps, every thread not higher at 120 and lower at 1000, the present's thread lower at both; the GPU's frame at 1000 fps and uncapped not higher; lavapipe not lower; the kit's mark and the groups' order tested; every pixel and hash unchanged |
| [16o](steps/m6-16o.md) (done) | A draw's values computed once a vertex: the values a native fragment shader computes from its draw's block words alone, by operations that give the same bits in either stage, computed by the vertex shader and passed flat in locations the fragment reads nothing else at | Offscreen in the town walk played, the GPU's frame at 1000 fps and uncapped lower by about the prototype's saving, in µs and cycles; lavapipe not lower; every thread at 120 and 1000 fps not higher; the fragment programs load no block word at an index the same over a draw while a location is free; every pixel and hash unchanged |
| [16p](steps/m6-16p.md) (done) | The combiner in floats: a native fragment shader's stages, fog and alpha test in floats from 0 to 1, as a GPU's own math does, GX's 8-bit steps kept as the Exact tier's by `sonar.video.exact_materials`, off by default for a window; indirect lookups, compare operations, depth textures and coordinates that wrap or add exact in either | Offscreen in the town walk played, the GPU's frame at 1000 fps and uncapped lower by about the prototype's saving, in µs, cycles and instructions issued; lavapipe not lower; every thread at 120 and 1000 fps not higher; floats against GX's steps within the bounds the test states; with GX's steps every pixel and hash unchanged |
| 16q | No compute pass at a present: an unskinned draw's transform blended in the vertex stage, the skinned draws' joints on the CPU by 16e's blend, the dispatch kept where motion vectors are on | The GPU's frame at 1000 fps and uncapped lower by the prototype's saving, in µs and cycles; lavapipe not lower; the CPU not higher; the blended transforms byte for byte the CPU's at every alpha; every pixel and hash unchanged, zero unexplained snaps |
| 16r | A replay skipped where its inputs repeat: each program's last replay kept with the bytes it read, and its output taken where they are the same | Offscreen at 120 and 1000 fps, the game's thread and every thread lower by the prototype's saving; the town replay's instructions lower; the differential test, every golden and every hash unchanged |
| 16s | Metal: the native shaders' SPIR-V turned into MSL at runtime by SPIRV-Cross on Apple's platforms | Every module the scenes draw turned into MSL without error on Linux; the pictures on a Mac its spec names |
| 16t | Direct3D 12: DXIL for the native shaders, its writer researched first in a change of its own | The scenes and goldens on a Windows host its spec names |
| 16u | No fallback: the general shader, specialized shaders and their setting, call, counts and list table deleted; a present waits for a pipeline still being made, each wait counted with its time | The port's replay with no wait after warm-up, a first run's waits published; every golden unchanged |
| 17a | The identity and marks 9b leaves to the replay: view ids, camera cuts and turns past 90° in a tick, the other pools, texture-scroll wraps, lights kept apart where the game's light list changes, and a per-view snap distance when a port needs one | The sweep at 144 Hz and 360 Hz on the extended town replay, with zero unexplained snaps and nothing stray |
| 17b | The town against Dolphin: Dolphin's movies of the town replay, its traces, and the town's scenes against Dolphin's frames | The town's scenes matching Dolphin's at 1x, the goldens at 40 scenes; the Dolphin traces of the town replay matching, or each divergence explained |

**Specs.** A step's number in the table links to its spec, a file of its own in [steps/](steps/README.md). Step 1 was done when the table was written, and has none. Steps 16q to 16u, 17a and 17b are specified the same way, each in a document change of its own, before it starts; until then their rows say only what they must prove. Nine groups of steps have an overview, which says why their work was split into steps and what was found and decided for the group, its steps not yet specified among them: [6b to 6n](steps/m6-6b-to-6n.md), [7a to 7h](steps/m6-7a-to-7h.md), [the presentation steps](steps/m6-presentation.md), [10a to 10d](steps/m6-10a-to-10d.md), [14a to 14g](steps/m6-14a-to-14g.md), [the native renderer](steps/m6-native-renderer.md), [16d to 16h](steps/m6-16d-to-16h.md), [16i to 16k](steps/m6-16i-to-16k.md) and [16l to 16r](steps/m6-16l-to-16r.md).

**Order.** Steps are numbered in the order they are built, and the table is in that order: the steps built, then the one being built, then those to come, as [Active work](#active-work) names them. A built step keeps its number. A step put before steps not yet built takes its place's number, and they are renumbered, in the document change that puts it there. The numbers steps had before 2026-11-11, 2026-11-13, 2026-11-14, 2026-11-15 and 16l's, 16n's, 16o's and 16p's insertions later that day, which older commits use, are in [steps/README.md](steps/README.md#numbers-before-2026-11-11).

- **Step 8** was dropped after 7h ([Step 8](steps/m6-8.md)): the lists compile at first use, and the kit keeps each program by its list.
- **Step 16i** was dropped after its prototype ([Step 16i](steps/m6-16i.md)): within SDL_GPU a read can choose among a view's textures only by a switch, which took the GPU's frame about 10 µs higher.
- **Step 16m** was dropped after its prototype ([Step 16m](steps/m6-16m.md)): a slot pushed with each call costs NVIDIA's GPU nothing, but in the town nearly every call pushes its slots, and each push makes SDL_GPU bind the draw's sets again, so the present's thread took about 2 points of a core more at 1000 fps, and lavapipe ran a third slower.
- **Step 16n** was put after 16m, before 16q: the town walk, played, found the binds 16m was to cut coming from draws emu64 never marks order-independent, and a prototype that marked its opaque draws and ordered them by material and textures cut the binds with nothing pushed ([Step 16n](steps/m6-16n.md)).
- **Step 16o** was put after 16n, before no compute pass at a present: the town's shaders, read after 16n, computed at every pixel values the same over a draw, and a prototype that computed them once a vertex took the GPU's frame at 1000 fps 18% fewer cycles, more than the steps after it are to save ([Step 16o](steps/m6-16o.md)).
- **Step 16p** was put after 16o, before no compute pass at a present: the town's fragment shaders, read after 16o, still computed GX's integer combiner at every pixel, and a prototype that drew it in floats took the GPU's frame at 1000 fps 17% fewer cycles and its instructions issued 65% fewer ([Step 16p](steps/m6-16p.md)).
- **Steps 16a to 16u** come before 17a and 17b. The player's build ran no better than the GX front end had, and an audit found the GPU interpreting every classic material, the part of a translation layer D43 was to leave behind, and a followed window drawing past its size. The GPU's cost is what a player feels first, and the replay and goldens of 17a and 17b are measured on the renderer the port keeps ([the native renderer](steps/m6-native-renderer.md)).
- **Steps 16d to 16h** come before 16s to 16u. 16c's measure found most of a frame's cost outside the shaders: in the waits' spin, in each present's redoing a tick's work, and in the GPU's frame drawn as the console's. Metal, DXIL and the general shader's deletion cut no cost on a host that draws natively today ([the frame's cost](steps/m6-16d-to-16h.md)).
- **Steps 16i to 16k** come before 16s to 16u. After 16h the frame still missed its targets at 1000 fps, 15 % of a core and 100 µs of the GPU, and the overview of 16d to 16h breaks a missed target down before the native renderer's last steps, which cut no cost on a host that draws natively today ([the targets broken down](steps/m6-16i-to-16k.md)).
- **Steps 16l to 16r** come before 16s to 16u. After 16k the frame still missed both targets at 1000 fps, and the overview of 16i to 16k breaks a target still missed down again before the native renderer's last steps ([the targets broken down again](steps/m6-16l-to-16r.md)).

Weighted skinning, which J3D's and HSD's envelopes need, is M7's. The other work above runs beside these steps, each item with its own tests.

**Exit:**

- Town gameplay runs on Windows, Linux and macOS (64-bit), simulates at the console's video rate and presents smoothly at 144 Hz and 360 Hz.
- Port goldens match Dolphin for at least 20 scenes, at 1x with every enhancement off.
- The emu64 differential test passes at every golden tick.
- No classic material is interpreted on the GPU: each is drawn by shaders written for it (D47), and a followed window draws only the pixels its box shows.
- On the reference host at 2560 × 1369, the title's demo runs at 5000 fps or more uncapped, and at 1000 fps takes at most 15 % of a core and 100 µs of the GPU a frame ([the frame's cost](steps/m6-16d-to-16h.md#the-targets)).
- The town replay stays within the performance budgets ([validation.md](validation.md)) at 360 Hz. Its CPU time per tick and per presented frame, and its draws and batches, are published beside the GX front end's drawing the original emu64 in the same build.
- Windows dragged and resized between 4:3, 16:9 and 21:9, and to sizes between, while the game runs lay out again from the next present: the 3D view keeps its vertical field of view, and the menus and HUD keep their anchored places, at the UI scale set and within the safe area. With widescreen off the game shows its original 4:3, pillarboxed. Each upscaler has a golden at its tier.
- Every capability that applies to the game is shown working or listed with its reason.
- The replay hash matrix agrees on every private CI host for 108,000 ticks (30 minutes at 60 Hz) of scripted play.
- Dolphin traces match for the same replays, or each divergence is explained.
- The floating-point helpers pass their differential tests.
- Interpolation shows zero unexplained snaps.
- A town saved in Dolphin loads in the port, and a town saved in the port loads in Dolphin, including as the visited town in the second slot.
- Seam complete: the port's build links no GX front end. Seam audit counts are published.
- Every criterion above is measured on that build, so the interpolation, enhancements and performance it shows are the native path's. Results taken earlier through the GX front end do not count toward the exit.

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
- Programmable materials: the game's Maxwell shaders translated into core's material IR, with the control flow it gains here, by a separate tool on the player's machine ([decisions.md](decisions.md) R9), and written for each backend as classic materials are (D47); or shaders rewritten by hand.
- The real-thread and fiber model.

**Exit:** set when the entry criterion is met and the seam is measured.

## Later test platforms and ports

Other decompilations serve as test content without becoming ports. Their FIFO logs join the oracle corpus, and their middleware tests kit design. Melee (HSD) is the first candidate, because it is fully matched and has a different middleware from both ports. A kit or port for it is built only when it tests something the first two do not.

Phantasy Star Online Episode I & II Plus becomes a port once its decompilation is matched: Ninja and Ginja's models compiled into core models through the retained path, MusyX through `kits/musyx`, and the GX calls its game files make converted to kits and seam files. pso-rewritten is the reference for its presentation and menus.
