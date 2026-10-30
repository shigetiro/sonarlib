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
- An example program that simulates at 30 Hz.

**Exit:**

- The example passes the frame-rate sweep's simulation-identity requirement at every rate.
- Input replay is deterministic across rates.
- CPU-model tests cover priority handoff, interrupt exclusion and alarm timing.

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

## M6: First port

The proposed first port is Melee; [decisions.md](decisions.md) Q4 records the choice.

Work:

- **`kits/hsd`:** GX in HSD's 17 files, display lists, envelope skinning, JObj identity.
- **Audio:** AX-style voice mapping for `synth.c` and `axdriver.c`.
- **Platform:** pad, saves, and the loop hookup in the scene loop.
- **Importer:** `.dat` conversion through the schema tool.
- **Transitional front end:** used for `lb` and `mp` drawing at first, then burned down.

The port starts as a 32-bit build and then moves to 64-bit.

**Exit:**

- The game boots to stage gameplay on Windows, Linux and macOS (64-bit).
- Port goldens match Dolphin for at least 20 scenes.
- The determinism test holds for 36,000 ticks (10 minutes) of scripted play.
- Interpolation is smooth above 60 Hz with zero unexplained snaps.
- Seam audit counts are published.

## M7: Second port

The proposed second port is Animal Crossing.

Work:

- **`kits/emu64`:** a native backend for emu64's F3DEX2 interpreter.
- **Interpolation:** owner tagging at `Actor_draw`, plus matrix-stack identity.
- **Tick rate:** follows `SetGameFrame`.
- **Pointers:** `Gfx` widening.
- **Audio:** `jaudio_NES` through a PCM stream voice.
- **Seam files:** the JSystem 2D and EFB copy sites.
- **Scope:** the NES emulator is out of scope until its assembly is converted.

**Exit:**

- Town gameplay simulates at 20 Hz and presents smoothly at 144 Hz.
- Port goldens match Dolphin.
- Seam audit counts are published.

## M8: JSystem and Twilight Princess

Work:

- **Kits:** `kits/jsys` (J3D, J2D, JPA, JUT, JKR) and `kits/jaudio`.
- **Port:**
  - Twilight Princess's game seam files: weather, the draw list, `m_Do_graphic`, `m_Do_ext`;
  - the depth query adapted for `GXPeekZ` callers;
  - copy-based effects as named passes.

**Exit:**

- Port goldens match Dolphin.
- Behavior driven by depth queries matches the original in its replay tests.
- Seam audit counts are published.

## M9: Enhancements

- Temporal anti-aliasing and upscaling.
- Dynamic resolution.
- HDR output.
- Scene-aware shadows, reflections and lights, driven by kit and port tags.

**Exit:** each enhancement has a Liberty-tier golden, and is shown not to change simulation by the frame-rate sweep's identity requirement.

## M10: Switch

**Entry criterion:** a Switch target's platform and rendering code is matched and named. For Xenoblade Chronicles 2, that means the `ml::Dev*` devices and grlib's NVN users.

- `sead` platform layer on sonarlib.
- `ml::Dev*` kit.
- Programmable materials fed by offline Maxwell shader translation, or by rewritten shaders; [decisions.md](decisions.md) Q5.
- The real-thread and fiber model.

**Exit:** set when the entry criterion is met and the seam is measured.
