# Roadmap

Each milestone has exit criteria that a test or a measurement can check. A milestone is done when its criteria pass in CI, not when its code exists. Criteria that need a game run on private runners, with the developer's own copy built and imported as a player would ([porting-model.md](porting-model.md)); public CI runs the library's unit and synthetic tests. M1 and M2 can proceed in parallel; M3 depends on M2.

## Order of risk

The order puts the riskiest unknowns first:

1. **Can a native material model reproduce TEV content exactly?** Answered by M3's FIFO-log oracle, before any port exists.
2. **Does interpolation hold up on real game content?** Answered by M4 on synthetic scenes, then by the first port.
3. **How much port work do 64-bit and endianness need?** Answered by the first port. It may start as a 32-bit build.
4. **Do compiled middleware models draw exactly what the middleware drew?** Answered by M6's emu64 differential test, before any merging ([decisions.md](decisions.md) D43, R21).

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
- **Retained models in core:** skinning on the GPU, the mesh cache, models and instances, and merging ([rendering.md](rendering.md), Retained models). They are generic: J3D, HSD, Ninja and grlib use the same path.
- **`kits/jsys`, first part:** J2D, JKR and JUT, as Animal Crossing uses them.
- **`kits/dolphin_os`:** the SDK's OS objects on core `os` ([decisions.md](decisions.md) D41), under libultra's threads, message queues and timers and JSystem's `JKRThread`.
- **`kits/ultra`:** libultra's retrace events and controller reads on the retrace clock and `input`. Direct SDK calls outside OS in about 30 game files become Portability edits ([porting-model.md](porting-model.md)).
- **Interpolation:** owner tagging at `Actor_draw`, plus the compiled models' identity: each instance by its actor and list, each joint by its matrix slot.
- **Tick rate:** one tick per retrace. `SetGameFrame` maps to `sl_clock_set_retraces_per_tick`; the game only ever sets 1, since the path that sets 3 is never reached.
- **Pointers and types:** `Gfx` widening, `sonar/legacy_types.h`, and per-unit `char` signedness ([porting-model.md](porting-model.md)).
- **Audio:** `kits/jaudio`, first part: the DSP microcode of `jaudio_NES` rendered on the host, its frames played through the audio interface's stream voices. The CPU mixes (`rspsim.c`, `emusound.c`) through stream voices.
- **Resolution and widescreen:** any window size and aspect ratio, ultrawide included. A window dragged or resized between 4:3 and widescreen lays out again from the next present. Dynamic resolution.
- **Menu and HUD scaling:** at any resolution and aspect, menus, text and HUD keep their places relative to the display's edges and center, through the 2D layer's anchors. pso-rewritten is the reference for the behavior.
- **Upscaling:** every upscaler and anti-aliasing mode sonarlib has, tried in the port and switched at runtime from the settings menus.
- **Every capability:** each feature in [capabilities.md](capabilities.md) that applies to the game shown working in the port, or listed with the reason it does not apply.
- **Platform:** the loop hookup; `padmgr`'s retrace loop on the retrace clock, with rumble; the real calendar; reset through `sl_os_reset`; heap scale factors.
- **Saves:** `kits/card` and `formats/card`. The game's card code is kept and converts its structures at the card buffer, so saves import from and export to Dolphin.
- **Seam files:** the EFB copy sites in `m_play.c`.
- **Culling hook:** in `Actor_info_draw_actor`'s cull check, returning the game's result and the drawing result ([decisions.md](decisions.md) D40), so widescreen leaves simulation unchanged.
- **Tools:** `tools/seam-audit`, `tools/schema`, the contraction audit, sanitizer replays, Dolphin traces, the save converter.
- **Scope:** the NES emulator is out of scope until its assembly is converted. Until then the NES furniture stays in the game, and using one shows a message from the port instead of starting the emulator, as a Change. No Game Boy Advance is ever connected, so the game takes its own path for a missing one; island and e-Reader features are unavailable unless the port adds another way in, as a Change.

The port may start as a 32-bit build and then move to 64-bit.

**The GX front end is a test reference only.** The emu64 differential test draws the original emu64 through it. M6 is done only when every draw reaches core through validated kits and the port's build links no front end.

### Steps

The rendering path is built in this order. Each step ends with a proof that a test or a measurement checks, and the next starts once it passes. Correctness comes before speed: merging starts only when Dolphin goldens exist, so each merging step is proved by leaving them, the frame hash and the pixels unchanged.

| Step | Work | Proof |
|---|---|---|
| 1 (done) | `kits/emu64`'s materials: one object takes emu64's state commands and gives each draw a cached material, its combiner values and its textures | `kit_emu64` and `core_material_cache` |
| 2a | Skinning on the GPU sink: one joint a vertex, then weighted envelopes | A GPU test reads back skinned meshes and compares them with the same vertices transformed on the CPU, at both ticks and blended between them |
| 2b | The mesh cache | A null-sink test: one mesh per content, released after 30 frames unfound |
| 2c | Models and instances | The null sink resolves an instance to the same draws, transforms and order as its sections recorded one by one, and an instance whose kit records its sections in another order still matches them across ticks |
| 3 | emu64's compiler: a static display list into a model | Kit tests on hand-built lists: every triangle's vertices, through its slots' matrices, equal emu64's load-time math worked out by hand; each section's material equals the materials object's for the same commands run one by one; holes, `G_CULLDL`, nested calls, vertices reused across matrix loads, and entry and exit state |
| 4 | emu64's recorder: each frame's lists as instances, transforms, views and frame meshes | Null-sink tests: a scene recorded at two ticks with moved joints keeps every identity and snaps nothing; a menu's orthographic projection becomes a 2D layer view; the frame hash is fixed |
| 5 | Port glue and a runnable program: emu64's entry points on the kit, the owner hook at `Actor_draw`, main and loop, disc, and pads through `kits/ultra` | Town's first frame, headless. The emu64 differential test passes at its ticks. The first port goldens match Dolphin at 1x with enhancements off. Game code calls only emu64's entry points and its debug flags. |
| 6 | Merging in core: shared mesh buffers, per-draw values in storage buffers, indirect draws | Each part leaves the frame hash, the goldens and a GPU readback unchanged, and `sl_render_stats` shows fewer batches and bindings. `gpu_render_budget` and the town replay are measured against the step before and against the GX front end drawing the original emu64, in the same build. |
| 7 | Compiling at import: the static lists compiled into the imported data | A replay compiles no list after load, and its frames hash as step 6's |
| 8 | Presentation on: interpolation, resolution and widescreen, menu scaling, upscaling | The frame-rate sweep at 144 Hz and 360 Hz; zero unexplained snaps; goldens at each feature's tier; window resizes from 4:3 to 16:9 and 21:9 during a replay |
| 9 | J2D through `kits/jsys`, `m_play`'s EFB copies, the last direct GX calls | The seam audit counts no front-end uses; goldens unchanged |

The other work above runs beside these steps, each item with its own tests.

**Exit:**

- Town gameplay runs on Windows, Linux and macOS (64-bit), simulates at the console's video rate and presents smoothly at 144 Hz and 360 Hz.
- Port goldens match Dolphin for at least 20 scenes, at 1x with every enhancement off.
- The emu64 differential test passes at every golden tick.
- The town replay stays within the performance budgets ([validation.md](validation.md)) at 360 Hz. Its CPU time per tick and per presented frame, and its draws and batches, are published beside the GX front end's drawing the original emu64 in the same build.
- Windows resized between 4:3, 16:9 and 21:9 while the game runs keep the 3D view's vertical field of view and the 2D layer's anchors, and each upscaler has a golden at its tier.
- Every capability that applies to the game is shown working or listed with its reason.
- The replay hash matrix agrees on every private CI host for 108,000 ticks (30 minutes at 60 Hz) of scripted play.
- Dolphin traces match for the same replays, or each divergence is explained.
- The floating-point helpers pass their differential tests.
- Interpolation shows zero unexplained snaps.
- A town saved in Dolphin loads in the port, and a town saved in the port loads in Dolphin, including as the visited town in the second slot.
- Seam complete: the port's build links no GX front end. Seam audit counts are published.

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
- Dynamic resolution.
- HDR output.
- Post-processing Color and Effects stages ([rendering.md](rendering.md)).
- Distance and detail options: draw distance in both modes, far plane, level of detail, effect distance, fog ([rendering.md](rendering.md)).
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
- `kits/mldev`: the `ml::Dev*` devices and grlib, for Xenoblade 2. grlib's models become core models at import, recorded as instances with the same identity and merging as the GameCube kits ([decisions.md](decisions.md) D43).
- Programmable materials fed by offline Maxwell shader translation, or by rewritten shaders.
- The real-thread and fiber model.

**Exit:** set when the entry criterion is met and the seam is measured.

## Later test platforms and ports

Other decompilations serve as test content without becoming ports. Their FIFO logs join the oracle corpus, and their middleware tests kit design. Melee (HSD) is the first candidate, because it is fully matched and has a different middleware from both ports. A kit or port for it is built only when it tests something the first two do not.

Phantasy Star Online Episode I & II Plus becomes a port once its decompilation is matched: Ninja and Ginja's models compiled into core models through the retained path, MusyX through `kits/musyx`, and the GX calls its game files make converted to kits and seam files. pso-rewritten is the reference for its presentation and menus.
