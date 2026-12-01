# Architecture

This page describes how sonarlib is built inside: its layers and the rules between them, what each module owns, its
threads, a frame's path from game code to the window, and the build. It is for contributors to sonarlib. The rules for
code style and the public API are in the repository's `CONTRIBUTING.md`; the other guides describe the library from a
port's side.

## Layers

From the top down, each layer calls only the layers below it:

| Layer | Directory | Targets | What it is |
|---|---|---|---|
| Port | the port's own repository | the port's | The game's decompiled code compiled natively, its seam files, its loop and its importer |
| Kits | `kits/` | `sonar::kit_avetcp`, `sonar::kit_card`, `sonar::kit_dolphin_os`, `sonar::kit_dolphin_sdk`, `sonar::kit_emu64`, `sonar::kit_jaudio`, `sonar::kit_jsys`, `sonar::kit_musyx`, `sonar::kit_ninja`, `sonar::kit_pad`, `sonar::kit_vi` | The hardware-facing side of the SDK's libraries and of middleware, on core |
| Formats | `formats/` | `sonar::fmt_afs`, `sonar::fmt_card`, `sonar::fmt_disc`, `sonar::fmt_gx`, `sonar::fmt_prs` | The console's data: GX's textures, display lists and materials, disc images, memory cards, Sega's PRS compression, CRI's AFS archives |
| Core | `include/sonar/`, `src/core/` | `sonar::core` | The native API that games and kits call |
| Backends | `src/platform/`, `src/gpu/`, `src/material_ir/` | `sonar_platform`, `sonar_gpu`, `sonar_material_ir` | The SDL3 platform, the GPU layer on SDL_GPU, and the material IR with its SPIR-V writer; private to core |
| Base | `src/base/` | `sonar::base`, `sonar::legacy` | Allocation, containers, hashing, math, logging and jobs; the console's types and compiler rules for game code |

The other directories:

| Directory | What it holds |
|---|---|
| `gx-frontend/` | The GX front end, `sonar::gx_frontend`: development scaffolding that reads GX command streams into frames, the reference of sonarlib's tests ([The GX front end](testing.md#the-gx-front-end)). Not installed. |
| `shaders/` | The HLSL sources of the built-in shaders, compiled at build time into every format the build enables |
| `src/shared/` | `libsonar`'s one source file and its version script, for the shared build |
| `tools/` | The host tools, `sonar::import`, the GPU time layer (`gpu_timestamps/`), `sl-shader-cross` and `port/sl_port.py` |
| `tests/` | The tests outside the modules' own `tests/` folders, their harness and data |
| `examples/` | Whole programs on the stable API, which the tests run headless |
| `cmake/` | The build's modules and scripts |
| `third_party/` | Vendored code: basis_universal, SMAA, xxHash and the overlay's fonts; sonarlib's own patches on SDL |
| `docs/` | These guides |

Each format module and kit has the same layout: `include/sonar/fmt/NAME/` or `include/sonar/kit/NAME/` for its public
headers, `src/`, and `tests/`. Core's public headers are in `include/sonar/`, base's in `src/base/include/sonar/`.
Below `sonar/`, `base/` holds base's internal C++ headers and `dev/` the development API; neither is installed.

## Dependency rules

The build holds these rules through each target's links and include directories. Nothing else checks them, so a
change to a `CMakeLists.txt` that adds a link must keep to them.

1. `base` depends on the C and C++ standard libraries, the host's threads, and xxHash, which is private to it: no
   header includes xxHash's.
2. `sonar_platform` and `sonar_gpu` link `base` publicly and SDL3 privately. Only core and a few of their own tests
   link them, and their headers name no SDL or backend type. The platform includes `sonar/input.h` for its plain-data
   event and device types, and calls nothing in core: core calls it. A window reaches the GPU layer as an opaque
   native handle.
3. `sonar_material_ir` links only `base`; SPIRV-Headers is private to its sources. It builds with the shaders, only
   core and the tests link it, and its headers name no GPU, device, SDL or GX type.
4. `core` links `base` publicly, and the backends, the built-in shaders, basis_universal and RmlUi privately. It never
   includes `formats/` or `kits/`, and no public header names an SDL, RmlUi or backend type.
5. A format module depends on `base`. `fmt_gx` also links core, for the texture cache's native textures and the copies'
   descriptions.
6. A kit depends on core and on the format modules it declares: `emu64`, `jsys` and `ninja` on `fmt_gx`, `card` on
   `fmt_card` and privately on `fmt_gx`; `avetcp` on core alone. Kits do not depend on each other, except `dolphin_sdk`, which rests on
   `dolphin_os`, `vi`, `pad` and `card`; no kit depends on it. The sources of kits and formats use core only through
   its public headers, and may use base's internal containers; their tests may use core's internals.
7. `gx_frontend` links core and `fmt_gx`. Only sonarlib's tests link it. Core, formats and kits never use it, and no
   kit names a GX function: the `kits_no_gx` test reads every kit's library on ELF hosts.
8. The host tools may use core's internals, through the interface target `sonar_core_internal`, as the unit tests do.
   Ports link `sonar::core` and never see them.

## Module responsibilities

Core is one library, `sonar_core`, whose modules are directories of `src/core/`. Each module's internal headers sit
beside its sources and are included by the module's directory, such as `"render/frame.hpp"`.

| Module | Owns | Public headers |
|---|---|---|
| `runtime` | `sl_init`, the tick clock, the loop modes, presentation pacing, windows and their swapchains, settings and the settings file | `sonar/sonar.h`, `sonar/runtime.h`, `sonar/window.h`, `sonar/settings.h` |
| `render` | Resources with deferred release, frame recording and submission, preparation, the presenter's interpolation, the null and GPU sinks, the lowering of classic materials to native shaders and the material cache, the pipeline list, draw classes, lights, made normals, shadows, texture packs and levels, the effect and post chains, the overlay's renderer, captures and the GPU clock | `sonar/render.h` and `sonar/render/` |
| `audio` | Voices, the mixer, buses and aux effects, resampling, the audio thread and the sinks | `sonar/audio.h` |
| `net` | TCP and UDP sockets on the host's, readiness call backs, name lookups and the host's address | `sonar/net.h` |
| `input` | Devices, bindings, profiles, input per tick and per retrace, rumble, recording and replay, device scripts and the synthetic backend | `sonar/input.h` |
| `fs` | Mounts (host folders, packages, user folders), paths, asynchronous reads, the package format, the save store and the user directories | `sonar/fs.h`, `sonar/save.h` |
| `os` | The console CPU model: game threads on host threads with one CPU token, queues, alarms, interrupts, the time base, the retrace clock, the calendar, system settings and reset | `sonar/os.h` |
| `mem` | Arenas for main memory, ARAM and the game's heaps, and the program's data | `sonar/mem.h` |
| `log` | Log records and sinks, the log file and crash reports | `sonar/log.h` (in base) |
| `ui` | The overlay on RmlUi, built with `SONAR_WITH_UI`: sonarlib's pages, port pages, markup pages, the HUD and graphs | `sonar/ui.h` |
| `dump`, `goldens.cpp`, `measure.cpp` | State hashes and dumps with their symbol reading and comparison, goldens and measured runs: the development API | `sonar/dev/` |

Formats decode the console's encodings into native objects or plain data, and hold no runtime state of their own:

- `fmt_gx` decodes GX textures, display lists, vertex data and materials, describes copies, reads Dolphin's FIFO logs
  (`sonar/dev/gx_dff.h`), and keeps the texture cache that makes GX textures native ones, named as Dolphin names them
  for texture packs.
- `fmt_disc` reads GameCube disc images and their file systems.
- `fmt_prs` decodes and encodes PRS, the LZ compression of Sega's games.
- `fmt_afs` reads and writes AFS, the archives of the games built on CRI's ADX.
- `fmt_card` encodes and decodes card directory entries, reads GCI, GCS and SAV files, and reads, formats and changes
  card images.

Kits replace the hardware-facing side of a library for every game that uses it, and leave the library's own logic as
the decompilation wrote it:

- `dolphin_os` binds the SDK's OS objects to core `os`; `vi` puts the SDK's video library on the retrace clock; `pad`
  puts its pad library on `input`.
- `card` is the card library's memory card, each file kept in the save store in the GCI layout, with a store API that
  reads and changes the cards outside a running game.
- `avetcp` is AVE-TCP, the TCP/IP stack games linked for the broadband adapter, under its own names with C linkage,
  on core's network: its TCP and UDP calls, its name lookups and its set-up give the game's sockets to the host's,
  with the console's handles, codes and completions, which run on the stack's own thread. It has no driver, no PPP and
  no packets of its own. Like `dolphin_sdk`, it is a static library in every build.
- `dolphin_sdk` defines the SDK's OS, VI, PAD, CARD, DVD, AR, AI and DSP functions, and a few smaller libraries, once,
  under the SDK's names with C linkage: OS on `dolphin_os`, VI on `vi`, PAD on `pad`, CARD on `card`, DVD on the
  disc's mount, and AR and AI on core's memory and audio. It is thin glue, not an emulation of the hardware, and has
  no GX. It is a static library in every build, the shared one too, since the SDK's names are not sonarlib's API.
- `emu64` stands in for a display-list processor that drew on GX. It compiles display lists into programs and core
  models at first use, found again by content, records each task as instances of them, and gives each draw a native
  material through core's material cache. Geometry the game builds each task is recorded as frame meshes. A GX list
  the game builds is decoded by `fmt_gx` as data, and its EFB copies are recorded as core's copies.
- `jsys` records JSystem's J2D, `JUTResFont`'s glyphs and `JFWDisplay`'s clear as core's views and frame meshes.
- `jaudio` renders on the host the DSP microcode that JAudio's `jaudio_NES` drove, and lays out JAudio1's banks and
  wave sets and the sequenced engine's audio ROM as host structures.
- `musyx` is MusyX's hardware layer under MusyX's names with C linkage: it gives the voices, studios, aux callbacks
  and ARAM transfers the layer gave the DSP to core's voices, buses and memory, with no command list and no
  microcode. Like `dolphin_sdk`, it is a static library in every build.
- `ninja` reads Sega's Ninja library and Ginja, its GameCube port, from the console's bytes: resources, GVR and GVM
  textures as `fmt_gx` levels, and object trees. It compiles a tree's chunk models into one core model, with each
  vertex in the space of the node that wrote it, and records each draw as an instance whose joints are the nodes'
  matrices and whose materials it builds from the strips' flags and chunks. A compiled model is written as bytes an
  importer keeps and read again at load (`sl_ninja_model_write`, `sl_ninja_model_read`). It makes no GX calls.

[Kits and formats](kits-and-formats.md) describes each from a port's side.

## Threads

| Thread | Started by | Runs |
|---|---|---|
| Main | the program | Window events, presents (`sl_render_present`, `sl_window_present`), GPU submission and the overlay |
| Game threads | `sonar/os.h`, one host thread each | Game code, one thread at a time under the CPU token. The tick thread runs the ticks and records the frames: in game-thread mode the game thread that starts the runtime, in callback mode the thread that calls `sl_runtime_run`. |
| `sl-os-service` | `sl_os_start`, outside deterministic mode | Alarms that come due by the host clock |
| `sl-idle-driver` | the runtime, with os | Retraces while the tick thread waits: by the host clock, or in deterministic mode by moving virtual time while no game thread can run |
| Audio | `sl_audio_init` with device pacing | Audio frames as the device plays them; the frame callback runs in interrupt context |
| File workers | `sl_fs_init` | Asynchronous reads, delivered at the tick boundary or in interrupt context |
| `sl-net`, `sl-net-resolve` | `sl_net_init` | The sockets' readiness and every call back of the network; name lookups |
| Render worker | `sl_render_init` | The preparation of each submitted frame |
| GPU sink workers | the GPU sink | Pipelines, the specialized pipelines of classic materials, and writing the pipeline list |
| Other workers | texture packs, draw classes, dynamic resolution | Replacement textures and their levels, rule files, and the GPU clock |

Game threads and the main thread meet at one point, `sl_frame_submit`: the presenter keeps the two latest frames and
presents from them as often as the display needs. Neither waits for the other's work, with two exceptions: a submit
waits for a running present when the frame it replaces holds copies that nothing has run yet, and in goldens and
measured runs the game thread waits for the main thread, so a run is the same every time. In callback mode one
thread runs ticks and presents ([Loop modes](time-and-frames.md#loop-modes)). The workers are base's job system,
except the file workers, the os threads, the audio thread and the network's two threads.

## A frame's path

Drawing is retained: what the middleware draws becomes the library's objects once, and each tick records instances of
them and the values that change.

1. **Once.** A port's importer converts the game's files into a package. A kit compiles its middleware's models into
   core meshes, textures, materials and models, at import or at first use, found again by content. A classic material
   is an immutable object made from a description of GX's TEV stages and pixel state.
2. **Each tick, on the game thread.** The game runs its tick. Its kits and seam files record the frame: views,
   instances with stable identities, transforms, draws, lights and copies, and the few meshes game code writes anew.
   `sl_frame_submit` runs the sink's checks and the frame's hash, classes the draws where something wants them, and
   hands the frame to the render worker.
3. **On the render worker.** The frame's transforms are decomposed, its ids sorted and its draws ordered, and the sink
   works out what it can ahead of the present.
4. **Each present, on the main thread.** The presenter matches the two latest frames once a pair and blends their
   transforms at the present's alpha: on the GPU, by a compute shader, where the device takes SPIR-V, and on the CPU
   elsewhere. The GPU sink draws the views into the main target at the render resolution, each classic material with
   native shaders of its own and each run of order-independent draws that differ only in their transforms and anchor as
   instances of one draw. It runs the copies on the GPU, and draws the effects (bloom, ambient occlusion) between the
   scene and the game's 2D.
5. **Into the window.** The post chain antialiases, scales and sharpens the main target into the window's letterbox,
   the 2D layer draws at the window's resolution, the overlay draws over it, and the window presents.

By design a classic material is never interpreted on the GPU. As built, a general shader still draws a material while
its own shaders are being made, where they cannot be made, every material while specialized shaders are off (the
`sonar.video.specialized_shaders` setting off, or no window bound and no development call made), and every material on
Direct3D 12 and Metal, for which there is no shader writer yet
([How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it)). The general shader is an interpreter, which goes
against the library's design: a temporary fallback, planned for removal together with the
`sonar.video.specialized_shaders` setting once those writers exist. New code must not build on it.

Two kits also fall short of retained drawing as built: JSystem's J2D records each quad or line as a draw of its own,
and emu64 draws the display lists the game builds while it runs as frame meshes it works out on the CPU. Both are to be
compiled into models as the rest is.

Rendering's own guide covers each step from the API's side ([Rendering](rendering.md)).

## Build and dependencies

The top-level `CMakeLists.txt` adds the modules in dependency order: base, platform, GPU, material IR, core, formats,
kits, the GX front end, shaders, tools and examples, then the whole-library target, the documentation, the install and
the tests. The project needs CMake 3.25, C11 and C++20, and a little-endian host; configuring for a big-endian one
fails. Every target calls `sl_target_defaults`, which sets the language standards and the warning set, and turns
floating-point contraction off on every compiler, so simulation code gives the same results everywhere.

| Module | What it does |
|---|---|
| `SonarTargets.cmake` | `sl_target_defaults`, `sl_add_test` with the test tiers, and `sl_finalize_tests` for `check-tests` |
| `SonarSdl3.cmake` | SDL3: an installed SDL 3.4 or later, else a pinned release built from source, patched by `SonarApplyPatches.cmake` with sonarlib's fixes, and with `SONAR_SDL3_RAYS` (always from source) its ray query patches too |
| `SonarRmlUi.cmake` | RmlUi for the overlay: a pinned release built from source, with FreeType installed or pinned |
| `SonarBasisu.cmake` | basis_universal's transcoder from `third_party/basisu`, for texture packs' BC7 levels |
| `SonarShaders.cmake` | The shader build and `sonar_add_shaders`: glslang (installed or pinned), `sl-shader-cross` on SPIRV-Cross, and an installed DXC; GLSL ray query shaders, Vulkan only |
| `SonarLibrary.cmake` | `sonar::sonar`, and `libsonar` in a shared build |
| `SonarInstall.cmake` | The CMake package and, in a shared build, `sonarlib.pc` |
| `SonarDocs.cmake` | The `docs` target: these guides and the API reference, by Doxygen |
| `SonarTools.cmake`, `SonarDevTools.cmake` | Build steps a port adds with the host tools and the development tools |
| `SonarDecomp.cmake`, `SonarPort.cmake` | A port's units from a decompilation's `objdiff.json`, and a port built from a decompilation it never edits, with overlays that carry its changes |
| `SonarProfile.cmake` | Profile-guided builds |

`cmake/scripts/` holds what the tests and build steps run: the package, export, ABI, shader and test-manifest checks,
the repository's hygiene check, the decompilation unit reader and the embedding of the overlay's files.

[Building and packaging](building.md) lists the dependencies and their versions
([Dependencies](building.md#dependencies)), every option, the shared library and its binary interface check
([The shared library](building.md#the-shared-library)), and the host tools.

## Tests

Every test belongs to a tier, and a build runs the tiers in `SONAR_TEST_TIERS`. A module's unit tests sit in its own
`tests/` folder; the scenes, the oracle, the Dolphin tests and the package test are in `tests/`. Which preset runs
which tier, and what each needs, is in [sonarlib's own tests](testing.md#sonarlibs-own-tests); which presets a change
must pass is in `CONTRIBUTING.md`.
