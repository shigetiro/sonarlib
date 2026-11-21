# Architecture

## Layers

```
 port (one per game, in the game's own repository)
   game code from the decompilation, compiled natively
   game adapter: the game's seam files, loop hookup, asset importer
        │
 kits/            middleware adapters, shared across games
   dolphin_os · vi · pad · hsd · jsys (j3d, j2d, jpa, jut, jkr, jfw) · jaudio · musyx · ax · emu64 · sead · mldev
   card
   dolphin_sdk      the Dolphin SDK's functions, on the kits above it (D53)
        │
 gx-frontend      the GX front end: a test reference and a porting aid, in no player's build (D20)
        │
 formats/         console data formats, no runtime state of their own
   gx (texture, display-list and material decoders, FIFO logs) · thp (video)
   disc (GCM/ISO/RVZ reader) · card (original save files)
        │
 core             the native API games and kits call
   runtime (loop, clock, presentation, pacing) · render · audio · input · fs · os · mod · ui
        │
 backends
   gpu/sdlgpu (Vulkan, D3D12, Metal) · gpu/gl (GL 3.3+, GLES 3.0+) · SDL3 platform and audio
```

Every module also has a home in the repository:

```
include/sonar/      public C headers: one header per core module
src/core/           runtime, render (frame recording, blending, the null and GPU render sinks, the lowering of classic
                    materials to native shaders), audio, input, fs, os, mod, ui (the overlay on RmlUi, its sheet's
                    markup and stylesheet in ui/rml)
src/platform/       the SDL3 platform backend (windows, displays, events, gamepads, the PNG decoder), private to core
src/gpu/            the render hardware interface (RHI) and its sdlgpu/ backend, private to core (gl/ is not
                    built yet)
src/material_ir/    the material IR, its validation and its SPIR-V writer (sonar::material_ir), private to core;
                    built with the shaders
src/base/           allocators, containers, hashing (SHA-1 too), math, endian, ADPCM, logging, job system, and,
                    for game code, sonar/legacy_types.h (the console typedefs at fixed width), sonar/legacy_fp.h
                    (the console's fres and frsqrte estimates, single arithmetic and conversions),
                    sonar/legacy_math.h (the paired-single instructions and integer divides in C) and
                    sonar/legacy_compiler.h (CodeWarrior's extensions and intrinsics) and sonar/legacy_libm.h
                    (the C library's math under MSL's sl_legacy_ names), which sonar::legacy forces into a port's
                    game units with the exact-sim flags
formats/<name>/     each format module: include/sonar/<name>/ (its public C headers), src/, tests/; gx has its
                    display-list, texture and material decoders, mesh builder, FIFO-log reader and the texture
                    cache that makes GX textures native ones, named for texture packs as Dolphin names them
                    (sonar::fmt_gx); disc reads GameCube disc images
                    (sonar::fmt_disc); card reads and writes GameCube card images and GCI files (sonar::fmt_card)
kits/<name>/        each kit: include/sonar/<name>/, src/, tests/, built as sonar::kit_<name>; the kits built so
                    far are listed under Module responsibilities
shaders/            HLSL sources of the fixed shaders, compiled offline for every backend, and until M6 step 16y
                    the classic materials' general shader (D11, D47)
tools/              import framework (sonar::import), Dolphin capture, seam audit, schema converter
                    (sl-schema), package list, verify and extract (sl-package), symbol manifest (sl-symbols),
                    state-dump compare (sl-dump-compare), disc verify and extract (sl-disc), input recordings
                    built from replay scripts and shown as text (sl-replay), the GPU's own time by a Vulkan
                    layer and its analysis (gpu_timestamps/, Linux, never installed), a port's edits locked,
                    checked, overlaid and merged across the decompilation's commits (port/sl_port.py, never
                    installed), save converter, draw-class rule analysis, Maxwell shader translation (later).
                    Host tools may use base's and core's internals.
tests/              unit, integration, golden and sweep tests
examples/           small programs that exercise the API
docs/
```

## Dependency rules

The build enforces these rules: each module's `target_link_libraries` and include directories list only what the rules allow.

1. `base` depends on the C and C++ standard libraries, the operating system's own interfaces for threads, time and CPU intrinsics, which it wraps so that nothing above it needs them, and xxHash, vendored and private to it. Its headers expose none of them.
2. `core` depends on `base` and the backends. It never includes `formats/` or `kits/`.
3. A format module depends on `base`. It may depend on `core` only to build core objects (meshes, textures, materials) through the public API.
4. A kit depends on `core` and on the format modules it declares. Kits do not depend on each other, with one exception: `dolphin_sdk`, the Dolphin SDK's glue, rests on the SDK's own kits (`dolphin_os`, `vi`, `pad`, `card`), and no kit depends on it (D53). `jsys` is one kit with a part per JSystem library (J3D, J2D, JPA, JUT, JKR, JFW) and code they share.
5. Only ports and sonarlib's tests link `gx-frontend`. Core, formats and kits never depend on it.
6. Game code includes only `include/sonar/*`, kit headers, and its own game-adapter headers. It never includes backend headers or SDL.
7. Backends are private. Nothing above `core` names Vulkan, D3D12, Metal, OpenGL or SDL types. The platform backend links only `base` and SDL3 and reports neutral events. It carries them in `input.h`'s plain-data event and device types, the one core header it includes. It calls nothing in core; core makes the input calls. The GPU layer links only `base` and SDL3, and its headers name no backend type: a window reaches it as an opaque native handle.
8. `material_ir` links only `base`; SPIRV-Headers is private to its sources. Only `core`, which links it privately to lower classic materials (M6 step 16c), sonarlib's tests and M10's translator link it, and its headers name no GPU, device, SDL or GX type. Its headers are not installed.

## Module responsibilities

| Module | Owns | Does not own |
|---|---|---|
| `runtime` | Main loop, tick clock, presentation scheduling, frame pacing, the game-thread handoff, windows and displays, settings storage, state dumps and hashes (`src/core/dump`) | Game state, and restoring it from a dump |
| `render` | Frames, views, meshes, textures, materials, transforms and interpolation, render targets, copies, queries, the 2D layer, resolution, upscaling, post-processing; render sinks, the null and GPU ones in `src/core/render`, and the GPU sink's renderer for the overlay | Console formats |
| `audio` | Device, mixer, voices, buses, effects, codecs used by voices, the audio frame callback | Sequencers (they stay in middleware) |
| `input` | Devices, bindings, virtual controller profiles, per-tick and per-retrace input partitioning, rumble, recording and replay | Game-specific button meanings |
| `fs` | Virtual file system mounts, async reads, packages (the importer's output, mounted read only and checked by hash), user directories, save storage | Archive formats owned by middleware (RARC, `.dat`) |
| `os` | Threads, the console CPU model, message queues, alarms, fibers, the time base, the virtual retrace clock, the console calendar and system settings, reset, the arenas that hold the game's heaps and ARAM | The game's own heap managers, which run inside the arenas |
| `mod` | Mod loading, manifests, services, events, function hooks, mod lifecycle | Game services, which ports provide ([platform.md](platform.md)) |
| `ui` | The optional overlay (`SONAR_WITH_UI`), drawn by RmlUi: sonarlib's pages on a rail (Picture, Display, Audio and input, Console, Other, Saves, Statistics, Classes), ports' pages, settings changed live with Undo, routing input away from the game while it shows, and the draw data its renderer draws (`src/core/ui/draw.hpp`). Debug views and the mod manager come later. | Settings storage (`runtime`), GPU drawing |
| `formats/*` | Decoding console encodings into native objects or plain data | Game logic, runtime state |
| `kits/*` | Replacing the hardware-facing backend of a middleware or SDK library with core calls, for every game that uses it | The middleware's own logic, which stays as the decompilation wrote it |

The kits built so far:

- **`dolphin_os`** binds the Dolphin SDK's OS objects to core `os`: its message queues, threads, mutexes, conditions, alarms, interrupt state, time base, settings, reset and main memory (D41).
- **`vi`** puts the SDK's video library on the runtime's retrace clock, and **`pad`** its pad library on `input` (D44).
- **`emu64`** replaces Animal Crossing's emu64, its F3DEX2 interpreter. It keeps the N64 state emu64 keeps: the combine mode, othermode, geometry mode, colors, fog and lights. It compiles display lists into programs and core models at first use, records each frame's lists as instances of them (D43), gives each draw the native material emu64's GX state draws as, through core's material cache, and keeps its tiles and palettes as native textures through `formats/gx`'s texture cache.
- **`jsys`** records JSystem's J2D (its port, quads and lines) and `JUTResFont`'s glyphs, in runs on their pages, as core's views and frame meshes in materials of its own, the pages native textures through `formats/gx`'s texture cache, a format module it declares. It records `JFWDisplay`'s clear of the frame as a view at the EFB format's precision.
- **`jaudio`** renders the DSP microcode JAudio drove on the host, and lays out JAudio1's banks and wave sets and jaudio_NES's audio ROM as the host's structures ([audio.md](audio.md), Kits).
- **`dolphin_sdk`** defines the Dolphin SDK's functions under their own names for any GameCube port, on `dolphin_os`, `vi`, `pad` and `card` and on core: a port links it in place of glue of its own (D53; built by Project OSP's step 6).
- **`card`** is the console card library's virtual memory card, each file a GCI in the save store. Its views give the game its files in the host's layout, and its store API reads and changes the cards outside a running game, for `sl-card`. Each file's banner, C8 or RGB5A3, is decoded through `formats/gx` into its save's picture, which the overlay's Saves page shows.

## Public API conventions

The public API is C, so C game code, such as Animal Crossing's Zelda64 engine, calls it directly. A header-only C++ wrapper adds RAII and spans for C++ games.

- **Prefixes.** Functions are `sl_<module>_<verb>`, or `sl_<object>_<verb>` for a module's objects (`sl_texture_create`, `sl_frame_draw`), types are `sl_<name>`, constants are `SL_<NAME>`, and the C++ namespace is `sonar`. The library's own global variables are in namespace `sonar` or start with `sl_`, so state dumps leave them out by name. The library-wide calls name no module: `sl_init`, `sl_shutdown`, `sl_is_initialized`, `sl_api_version` and `sl_result_string`.
- **Handles.** Every handle is an opaque struct holding an index and a generation: `typedef struct { uint32_t id; } sl_mesh;`. A zero handle is invalid. A stale handle is detected in debug builds. Releasing a handle is deferred until no queued or presented frame refers to it, so the game may release objects at any point in a tick. Handles are for objects that frames can refer to. Working objects that the caller owns and no frame refers to, such as the GX front end (`sl_gxf`) and the GX format's mesh builder (`sl_gx_mesh_builder`), are pointers to opaque structs instead, destroyed when the caller says.
- **Descriptors.** Creation takes a descriptor struct suited to C99 designated initializers. A zeroed field means the documented default, so new fields never break old callers. A creation call with nothing to choose, such as `sl_gx_mesh_builder_create`, takes no descriptor until it needs one.
- **Errors.** Functions return `sl_result` or a handle. Nothing throws across the API. Programming errors assert in debug builds and log in release builds.
- **Threading.** Every function's header comment states which threads may call it: any thread, the game thread, or the main thread. A header whose functions all follow one rule may state it once at the top instead, as the GX format's headers and `gx_frontend.h` do.
- **Memory.** The game can supply an allocator through `sl_init`. The library never allocates per presented frame; see [validation.md](validation.md). The overlay shown is the one exception: RmlUi allocates through the C++ runtime as it lays out and as text changes, while the overlay hidden calls nothing in RmlUi and allocates nothing (D52).
- **Lifetime.** `sl_shutdown` stops the modules that depend on others first: the overlay, then input, render, windows, the runtime, the CPU model (`sl_os_stop`), the file system, settings, state dumps and hashes, and logging. The overlay stops before the renderer because it releases its textures there, and the file system after the CPU model because game threads read through it.
- **Versioning.** `SL_API_VERSION` follows semantic versioning starting at 1.0, for the API and the ABI alike ([decisions.md](decisions.md) D50). Before 1.0 both can change in any release. The rules that keep the ABI stable are written here with 1.0's work ([roadmap.md](roadmap.md), [1.0](roadmap.md#10-a-stable-api-and-abi)).

Example of the style, from `render.h`:

```c
sl_texture tex = sl_texture_create(&(sl_texture_desc){
    .width = 256, .height = 256, .format = SL_TEXTURE_BC1, .mip_count = 9,
    .data = pixels, .debug_name = "link_body",
});
```

## Threads

| Thread | Runs | Notes |
|---|---|---|
| Main | SDL events, presentation, GPU submission, pacing | SDL requires events and windows on the main thread on macOS |
| Game | The game's ticks: input, simulation, frame recording. Nothing that scales with display rate ([decisions.md](decisions.md) D32). | GameCube and Wii games may run several game threads under the console CPU model in [platform.md](platform.md), as host threads (D33) |
| Audio device | SDL audio stream callback: mixing | Never takes a lock the game thread holds for long |
| Audio frame | Middleware sequencers, on the console's audio frame cadence | Runs in *interrupt context*, which excludes game threads the way the console did |
| Workers | Asset loading, texture transcoding, pipeline compilation, frame preparation | Job system from `base` |

The game thread and the main thread meet at one point: frame submission. The game ends a tick by submitting its recorded frame. The presenter keeps the two latest frames and renders as many presented frames from them as the display needs. Neither thread waits on the other, except when the presenter has no new frame and interpolation is off. A port's goldens and measured runs are the other exception ([validation.md](validation.md), Port goldens and Performance budgets): there the game thread waits for the main thread, in `sl_goldens_frame` while a scene's frame is captured, or in `sl_measure_frame` after each submit until that frame is presented, once or at each of the display's times in its tick, so that the run is the same every time.

## A frame's path

Drawing is retained ([decisions.md](decisions.md) D9, D43): what the middleware draws becomes the library's objects once, and each tick records instances of them and the values that change.

1. **Once.** The player's build converts the game's textures and data to native formats at import (D16, D38). A kit compiles its middleware's models into core meshes, materials and models, at import where the data is in the game's files, or at first use where the executable holds it or the game builds it, found again by content. A classic material is an immutable object made from a TEV-equivalent description (D10).
2. **Each tick, on the game thread.** The game runs its tick as the console's CPU did, and its kits record the frame: views, instances of models with stable identities, transforms, the values that change per object, and the few vertex streams game code writes every frame. The game thread submits the frame and goes on.
3. **After the submit, on a worker.** The frame is sorted, batched and resolved into a render list of pipelines, bindings and buffer offsets (D32).
4. **Each present, on the main thread.** The presenter blends the two latest frames at the display's time and encodes the render list into the main target, at the render resolution: a followed window's box at the default render scale, or the logical display times a render scale set. The post chain scales the target to the window where it is not the box's size, and the 2D layer's views draw in the window at its own resolution ([rendering.md](rendering.md), Logical coordinates, resolution and widescreen).

The GPU's cost is to follow the pixels drawn and each material's own work. A followed window draws at its own box, the pixels it shows. Two parts of the path do not follow yet. M6's steps 16b, 16c and 16w to 16y change the first ([steps/m6-native-renderer.md](steps/m6-native-renderer.md)), and 16d to 16h the second ([steps/m6-16d-to-16h.md](steps/m6-16d-to-16h.md)):

- **Classic materials are native on SPIR-V only.** From step 16c, on a device that takes SPIR-V, each classic material draws with a vertex and a fragment shader that core lowers from its record through a generic material IR, at its pipelines' first make, and that do that material's work alone. Metal and a device that takes only DXIL still run the general shader, which interprets any material's TEV stages for every pixel, and its texture coordinate generators and lighting channels for every vertex, from words in a buffer, until steps 16w and 16x write their formats; 16y then deletes it (D47).
- **A frame costs more than its work.** After 16c a wait spun the last 200 µs before its deadline; each present blends every transform on the CPU and writes, uploads and encodes every draw again, though the frame changes once a tick; and the GPU's frame is drawn as the console's was, with a copy into the window, clears drawn over the whole target and opaque draws in the game's order. 16d slept the waits to their deadlines on Linux, with no spin; 16e blends on the GPU from records written once a tick (D32), on SPIR-V; 16f draws a present in the bound window's present, one command buffer, its main pass straight into the window's image where that shows the target pixel for pixel and its first clear as the pass's load op; 16g samples every read nothing moves at the level the device takes from its coordinate; 16h keeps the lists a game builds each tick, found again by their commands, and a port hashes frames only where a run reads the hash; 16j binds the blend's motion buffers only where motion vectors are on, draws a pair's first present at alpha 1 without them on the CPU's path, drains the window's events near a partition's deadline and decomposes the cameras once a pair; 16k hashes emu64's texels again only where they may have changed, and resamples the mix four outputs at a time; 16l draws a pass drawn straight again at a tick's latch only where the latch lets go of its frames; 16n has emu64's kit mark its opaque draws order-independent, and core groups a run of them by material and textures, so a present binds fewer pipelines and textures.

## Build and dependencies

- **Toolchain.** CMake 3.25 or newer with presets. C11 and C++20. Clang, GCC and MSVC.
- **Platforms.** Windows x64 and arm64, Linux x64 and arm64, macOS arm64 and x64. Android and iOS are possible later because SDL3 and the GLES path cover them.
- **Runtime dependencies:**
  - SDL3 3.4 or newer: the system's when CMake finds it, else fetched at 3.4.18 (`SONAR_FETCH_SDL3`, on by default) and linked statically. `SONAR_WITH_SDL3=OFF` builds without it.
  - xxHash
  - a GL loader generated from the Khronos registry
  - RmlUi, for the overlay: fetched at 6.3, pinned by SHA-256 (`SONAR_FETCH_RMLUI`, on by default; `FETCHCONTENT_SOURCE_DIR_RMLUI` names a local copy). It builds as the private static target `sonar_rmlui`, from its core and its FreeType font engine alone, without its samples, backends, plugins, debugger or Lua, and without sonarlib's warning flags (`cmake/SonarRmlUi.cmake`). The overlay gives it its file, system and render interfaces. `SONAR_WITH_UI=OFF` builds without RmlUi, FreeType and the overlay.
  - FreeType, which RmlUi renders text by: the system's when CMake finds it, else fetched at 2.15.0 from its official site, pinned by SHA-256 (`SONAR_FETCH_FREETYPE`, on by default), built without zlib, bzip2, PNG, HarfBuzz and Brotli and linked statically.
  - the overlay's fonts, vendored unmodified in `third_party/fonts` and built into the library (`cmake/scripts/embed.cmake`): Figtree 2.0.3's Regular, Medium, SemiBold and Bold, JetBrains Mono 2.304's Regular, and `lucide-sonar.ttf`, the icons the sheet draws cut from Lucide 1.70.0's font by `tools/fonts/lucide_subset.py`.
  - basis_universal's transcoder, vendored whole and unmodified in `third_party/basisu` from its official repository at commit 073eb6a (2026-10-30): its BC7 decoder and its encoder, `bc7f`, make the levels of a texture pack's replacements ([rendering.md](rendering.md), Texture replacement). It builds as the private static target `sonar_basisu`, without sonarlib's warning flags, with the transcoder formats sonarlib does not use left out (`cmake/SonarBasisu.cmake`).
  - a function-hooking library and a script runtime, optional, for mods (D37, Q16)
- **Build-time tools** (`cmake/SonarShaders.cmake`, [rendering.md](rendering.md) Shaders):
  - glslang 14 or newer (HLSL to SPIR-V): the system's when CMake finds it, else glslang 16.6.0 built from source with SPIRV-Tools and SPIRV-Headers from Vulkan SDK 1.4.363.0 (`SONAR_FETCH_SHADER_TOOLS`, on by default). Building SPIRV-Tools, for glslang or spirv-val, needs Python 3.
  - sl-shader-cross (SPIR-V to MSL, GLSL and ESSL): sonarlib's tool in `tools/shader_cross`, always built with SPIRV-Cross from Vulkan SDK 1.4.363.0, so every host generates the same code.
  - DXC (HLSL to DXIL): only an installed one. `SONAR_SHADERS_DXIL` is `AUTO` (DXIL when DXC is found), `ON` or `OFF`.
  - SPIRV-Headers, always fetched at configure for the shader build, at Vulkan SDK 1.4.363.0 and pinned by SHA-256 (`FETCHCONTENT_SOURCE_DIR_SPIRV_HEADERS` names a local copy). The material IR's writer includes it, and a built glslang's SPIRV-Tools reuses it.
  - spirv-val, required when tests build: the system's when CMake finds it, else built from the pinned SPIRV-Tools with its executables (`SONAR_SPIRV_VAL_EXECUTABLE` names one). The shader test and the material IR's tests validate SPIR-V with it.
  - Downloads are pinned by SHA-256. The tools build for the host as separate projects, without sonarlib's warning and sanitizer flags.
  - `SONAR_BUILD_SHADERS` turns the shader build on. It is on by default when tests or examples build. `SONAR_SHADERS_MSL`, `SONAR_SHADERS_GLSL` and `SONAR_SHADERS_ESSL` turn single formats off. The core library builds without shaders.
- **Decompilation units** (`cmake/SonarDecomp.cmake`, [porting-model.md](porting-model.md) Types and compiler rules): `sonar_decomp_read_units` reads a decompilation's units from the `objdiff.json` its configure step writes, through `cmake/scripts/decomp_units.py`, so it needs Python 3. `sonar_decomp_add_units` adds them to a port's target, each with its `char` signedness and macros.
- **A port's layout** (`cmake/SonarPort.cmake`, `tools/port/sl_port.py`, [porting-model.md](porting-model.md) Where a port lives, M7 step 1a): `sonar_port_read` runs `sl_port.py configure` for a port kept as a repository of its own, which checks its edits against its lock and writes the overlays that carry its overridden functions, then reads the units as `sonar_decomp_read_units` does. It needs Python 3.11, git and clang's Python bindings (`clang.cindex`) with libclang, which locate each overridden function's definition in the decompilation's source.
- **A profile-guided build** (`cmake/SonarProfile.cmake`, M6 step 16r). `SONAR_PROFILE=GENERATE` builds every target that links `sonar::base`, the library's, its tools' and a port's, to count its branches and calls into `SONAR_PROFILE_DIR`, by default the build's `profile/`. `ctest -L profile_training` trains it, and `SONAR_PROFILE=USE` builds the same tree again from the counts. It takes GCC or Clang, and Clang's counts need `llvm-profdata`. The flags are the interface target `sonar_profile`'s, which `sonar_base` links in the build's interface alone, so an installed library carries none of them; a GENERATE build's installed archives count as they run, so its `sonar::base` links the compiler's counting runtime. `_Exit` and `_exit` skip the exit handlers that write a run's counts, so in a GENERATE build every link that takes the flags wraps both, and the wrappers write the counts first (`src/base/profile_exit.c`); Apple's linker has no `--wrap`. `OFF`, the default, adds nothing. The counts are a host's and a source's, and no tree keeps them.
- **Licenses.** sonarlib is GPL-3.0-or-later ([decisions.md](decisions.md) D18). Every dependency must be GPLv3-compatible; those named here are under zlib, MIT, BSD or Apache 2.0, and glslang's generated parser is GPL-3.0 with the Bison exception. SPIRV-Headers is under MIT; SPIRV-Tools, under Apache 2.0, runs in the build and the tests only. DXC is under the NCSA license. The FSR 1 shaders are adapted from MIT-listed sources of AMD's FidelityFX SDK, with AMD's notice kept in each. SMAA is vendored unmodified in `third_party/smaa`, under MIT. The ambient occlusion's estimator is adapted from Intel's XeGTAO, under MIT, with Intel's notice kept in it. basis_universal is under Apache 2.0, its `LICENSE` and `NOTICE` kept beside it and installed with the package in `share/doc/sonarlib/basisu`, as its notice asks of a redistribution. RmlUi is under MIT and FreeType under the FreeType License (FTL), whose credit goes in a port's documentation. Figtree and JetBrains Mono are under the SIL Open Font License 1.1 and Lucide's icons under ISC; their licenses are kept beside them and installed in `share/doc/sonarlib/fonts`. Proprietary binaries are never linked. Vendor upscalers load as plugins under D28.

Ports consume sonarlib in one of two ways: as a CMake package (`find_package(sonarlib)`), or as a subdirectory, which a port's build fetches at its pinned commit or takes from a checkout ([decisions.md](decisions.md) D15). A port uses only what the targets export and `cmake/SonarPort.cmake`, never a path into sonarlib's sources. Kits, format modules and the front end are separate targets (`sonar::kit_hsd`, `sonar::fmt_gx`, `sonar::gx_frontend`), so a port links only what it uses. The target that holds a port's game units links `sonar::legacy`, which gives them CodeWarrior's spellings, the console's math library and the exact-sim flags ([porting-model.md](porting-model.md), Types and compiler rules and Floating-point determinism). `cmake --install` installs the package (`SONAR_INSTALL`, on when sonarlib is the top-level project; cmake/SonarInstall.cmake): the public headers, the static libraries with the private ones they link (RmlUi's among them, without its headers), and the fonts' licenses. SDL and FreeType built from source install beside it, and the package finds an installed SDL and FreeType the way sonarlib's build did. `sonar_add_shaders`, the decompilation helpers and the host tools are not part of it yet. The package test builds and runs tests/package against an install in the build tree.
