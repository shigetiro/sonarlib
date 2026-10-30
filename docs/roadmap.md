# Roadmap

Each milestone has exit criteria that a test or a measurement can check. A milestone is done when its criteria pass in CI, not when its code exists. M1 and M2 can proceed in parallel; M3 depends on M2.

## Order of risk

The order puts the riskiest unknowns first:

1. **Can a native material model reproduce TEV content exactly?** Answered by M3's FIFO-log oracle, before any port exists.
2. **Does interpolation hold up on real game content?** Answered by M4 on synthetic scenes, then by the first port.
3. **How much port work do 64-bit and endianness need?** Answered by the first port. It may start as a 32-bit build.

## M0: Foundation

- Repository layout, CMake presets, and CI on Linux, Windows and macOS.
- `base`: allocators, containers, hashing, math, endian, logging, jobs.
- The test-tier registration and the guard against tests that are registered but never run.
- Hygiene checks for committed files.

**Exit:** an empty library and its unit tests build and pass on all three platforms with Clang, GCC and MSVC.

## M1: Runtime and platform

- Window and display handling.
- The tick clock: rational rates, rate changes, catch-up limit.
- Pacing modes.
- Input: devices, profiles, per-tick partitioning, recording and replay.
- Virtual file system, settings and logging.
- The console CPU model: token, interrupt context, message queues, alarms.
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
  - the GX front end;
  - the `.dff` reader.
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

**Exit:**

- All four frame-rate sweep requirements pass on animated synthetic scenes, including camera cuts, teleports and rate changes.
- The CPU and allocation budgets in [validation.md](validation.md) are met.

## M5: Audio

- Device and mixer.
- The voice engine.
- ADPCM and stream codecs.
- Effects.
- The audio frame callback in interrupt context.
- The null sink.

**Exit:** the audio tests in [validation.md](validation.md) pass, with effects within tolerance of Dolphin's low-level DSP emulation.

## M6: First port, Animal Crossing

Animal Crossing is the first test platform ([decisions.md](decisions.md) D21). Almost all of its 3D drawing passes through one file, emu64, so its seam is the smallest of the measured decompilations. Gameplay ticks at 20 Hz, which makes interpolation easy to judge. It also starts `kits/jsys`, because the game uses JSystem's 2D, kernel and utility libraries.

Work:

- **`kits/emu64`:** a native backend for emu64's F3DEX2 interpreter.
- **`kits/jsys`, first part:** J2D, JKR and JUT, as Animal Crossing uses them.
- **Interpolation:** owner tagging at `Actor_draw`, plus matrix-stack identity.
- **Tick rate:** follows `SetGameFrame`.
- **Pointers:** `Gfx` widening.
- **Audio:** `jaudio_NES` through a PCM stream voice.
- **Platform:** pad, saves, and the loop hookup.
- **Seam files:** the EFB copy sites in `m_play.c`.
- **Scope:** the NES emulator is out of scope until its assembly is converted.

The port may start as a 32-bit build and then move to 64-bit.

**Exit:**

- Town gameplay runs on Windows, Linux and macOS (64-bit), simulates at 20 Hz and presents smoothly at 144 Hz and 360 Hz.
- Port goldens match Dolphin for at least 20 scenes.
- The replay hash matrix agrees on every CI host for 36,000 ticks (30 minutes at 20 Hz) of scripted play.
- Dolphin traces match for the same replays, or each divergence is explained.
- The floating-point helpers pass their differential tests.
- Interpolation shows zero unexplained snaps.
- Seam audit counts are published.

## M7: JSystem and Twilight Princess

Twilight Princess is the second test platform. It completes `kits/jsys`, the kit most likely to be reused, because JSystem underlies many other GameCube and Wii games. It is also the one target with a mature aurora-based port, Dusklight, so the two approaches can be measured on the same game.

Work:

- **Kits:** the rest of `kits/jsys` (J3D, JPA) and `kits/jaudio`.
- **Port:**
  - Twilight Princess's game seam files: weather, the draw list, `m_Do_graphic`, `m_Do_ext`;
  - the depth query adapted for `GXPeekZ` callers;
  - copy-based effects as named passes.

**Exit:**

- Port goldens match Dolphin.
- Behavior driven by depth queries matches the original in its replay tests.
- Seam audit counts are published.
- A comparison with Dusklight is published: lines of port code, decompilation files edited, CPU time per presented frame at 144 Hz and 360 Hz, and snaps per hour of replay.

## M8: Enhancements and scene understanding

- Temporal anti-aliasing and upscaling.
- Dynamic resolution.
- HDR output.
- Draw classes from the hardware model, kits, analysis and rule files ([capabilities.md](capabilities.md)).
- Extra views of a recorded frame: shadow maps, planar reflections, photo mode.
- Shadows, reflections and lights driven by draw classes.

**Exit:**

- Each enhancement has a Liberty-tier golden.
- The frame-rate sweep's identity requirement shows that no enhancement changes simulation.
- In both ports, shadows and reflections work with rule files only, and no game code edited for them.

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
- `kits/mldev`: the `ml::Dev*` devices and grlib, for Xenoblade 2.
- Programmable materials fed by offline Maxwell shader translation, or by rewritten shaders.
- The real-thread and fiber model.

**Exit:** set when the entry criterion is met and the seam is measured.

## Later test platforms

Other decompilations serve as test content without becoming ports. Their FIFO logs join the oracle corpus, and their middleware tests kit design. Melee (HSD) is the first candidate, because it is fully matched and has a different middleware from both ports. A kit or port for it is built only when it tests something the first two do not.
