# Architecture

This page describes how sonarlib is built inside: its layers and the rules between them, its threads, and a frame's
path from game code to the window. It is for contributors; the other guides describe the library from a port's side.

## Layers

Each layer calls only the layers below it:

| Layer | Directory | What it is |
|---|---|---|
| Port | the port's own repository | The game's decompiled code compiled natively, its seam files, its loop and its importer |
| Kits | `kits/`, `kits/gc/` | The hardware-facing side of the SDK's libraries and of middleware, on core (`sonar::kit_*`); cross-platform kits sit in `kits/` and console-specific kits in `kits/<system>/` |
| Formats | `formats/`, `formats/gc/` | Readers of console data (`sonar::fmt_*`); cross-platform formats sit in `formats/` (`afs`, `prs`, `sfd`, `yaz0`) and console-specific formats in `formats/<system>/` (`gx`, `disc`, `card`, `rarc`) |
| Core | `include/sonar/`, `src/core/` | The native API that games and kits call (`sonar::core`) |
| Backends | `src/platform/`, `src/gpu/`, `src/material_ir/` | SDL3, the GPU layer on SDL_GPU, and the material IR with its SPIR-V writer; private to core |
| Base | `src/base/` | Allocation, containers, hashing, math, logging and jobs (`sonar::base`); the console's types and compiler rules for game code (`sonar::legacy`) |

Beside them, `gx-frontend/` holds the GX front end, test scaffolding that is never installed; `shaders/` the built-in
shaders' HLSL sources; `tools/` the host tools and `port/sl_port.py`; and `third_party/` vendored code and sonarlib's
patches on SDL. A format module or kit keeps its public headers in `include/sonar/fmt/NAME/` or
`include/sonar/kit/NAME/`, with `src/` and `tests/` beside them. Base's headers are in `src/base/include/sonar/`; below
`sonar/`, `base/` holds its internal C++ headers and `dev/` the development API, neither installed.

## Dependency rules

Each target's links and include directories hold these rules, and nothing else checks them, so a change that adds a
link must keep to them.

1. Base depends on the standard libraries, the host's threads and xxHash, which is private to it.
2. `sonar_platform` and `sonar_gpu` link base publicly and SDL3 privately. Only core and their own tests link them,
   and their headers name no SDL type. Core calls the platform, never the reverse.
3. `sonar_material_ir` links only base, and its headers name no GPU, SDL or GX type.
4. Core links base publicly, and the backends, the shaders, basis_universal and RmlUi privately. It never includes
   `formats/` or `kits/`, and no public header names an SDL, RmlUi or backend type.
5. A format module depends on base. `fmt_gx` and `fmt_sfd` also link core (`fmt_gx` for the texture cache's textures and
   copies, `fmt_sfd` for VFS streams).
6. A kit is defined with `sonar_add_kit()` (`cmake/SonarKit.cmake`) and depends on core and the format modules it
   declares. Kits do not depend on each other, except `dolphin_sdk`, which rests on `dolphin_os`, `vi`, `pad` and
   `card`. Kit and format sources use core only through its public headers.
7. Only sonarlib's tests link `gx_frontend`. No kit names a GX function; the `kits_no_gx` test reads every kit's
   library on ELF hosts.
8. The host tools and the unit tests may use core's internals through `sonar_core_internal`. Ports never see them.

## Core's modules

Core is one library whose modules are the directories of `src/core/`, each with its internal headers beside its
sources. `runtime` owns `sl_init`, the tick clock, the loop modes, pacing, windows and settings. `render` owns
resources, frame recording, the presenter's interpolation, the null and GPU sinks, material lowering and everything
drawn after the scene. `audio`, `input`, `net`, `fs` and `mem` own what their headers say. `os` is the console CPU
model: game threads on host threads with one CPU token, queues, alarms, interrupts and the clocks. `ui` is the overlay
on RmlUi, built with `SONAR_WITH_UI`. `dump`, `goldens.cpp` and `measure.cpp` are the development API in `sonar/dev/`.

## Threads

| Thread | Runs |
|---|---|
| Main | Window events, presents, GPU submission and the overlay |
| Game threads | Game code, one at a time under the CPU token; the tick thread among them records the frames |
| `sl-os-service` | Alarms that come due by the host clock, outside deterministic mode |
| `sl-idle-driver` | Retraces while the tick thread waits, by the host clock or by virtual time |
| Audio | Audio frames as the device plays them; the frame callback runs in interrupt context |
| File workers | Asynchronous reads, delivered at the tick boundary or in interrupt context |
| `sl-net`, `sl-net-resolve` | The sockets' readiness and the network's call backs; name lookups |
| Render worker and GPU sink workers | Each submitted frame's preparation; pipelines and the pipeline list |

Game threads and the main thread meet at one point, `sl_frame_submit`. The presenter keeps the two latest frames and
presents from them as often as the display needs, and neither side waits for the other's work. There are two
exceptions: a submit waits for a running present when the frame it replaces holds copies not yet run, and in goldens
and measured runs the game thread waits for the main thread so that a run is the same every time.

## A frame's path

Drawing is retained: what the middleware draws becomes the library's objects once, and each tick records instances of
them and the values that change.

1. Once, a port's importer converts the game's files into a package, and a kit compiles its middleware's models into
   core meshes, textures, materials and models, found again by content. A classic material is an immutable object
   made from a description of GX's TEV stages and pixel state.
2. Each tick, on the game thread, kits and seam files record the frame: views, instances with stable identities,
   transforms, draws, lights and copies, and the few meshes game code writes anew. `sl_frame_submit` checks and
   hashes the frame and hands it to the render worker.
3. On the render worker the frame's transforms are decomposed, its ids sorted and its draws ordered.
4. Each present, on the main thread, the presenter pairs the two latest frames and blends their transforms at the
   present's alpha, by a compute shader where the device takes SPIR-V. The GPU sink draws the views into the main
   target with each classic material's own shaders, runs the copies, and draws bloom and ambient occlusion between
   the scene and the game's 2D.
5. The post chain antialiases, scales and sharpens the main target into the window, the 2D layer and the overlay draw
   at the window's resolution, and the window presents.

A general shader that interprets classic materials remains as a temporary fallback: while a material's own shaders
compile, on Direct3D 12 and Metal, which have no shader writer yet, and with `sonar.video.specialized_shaders` off. New
code must not build on it. Two kits are not yet fully retained: JSystem's J2D records each quad as a draw of its own,
and emu64 works out the display lists the game builds while it runs as frame meshes on the CPU.

## The build

The top-level `CMakeLists.txt` adds the modules in dependency order. The project needs CMake 3.25, C11, C++20 and a
little-endian host; configuring for a big-endian one fails. Every target calls `sl_target_defaults`, which sets the
standards and warnings and turns floating-point contraction off, so simulation code gives the same results on every
compiler. The `cmake/Sonar*.cmake` modules fetch or find SDL3, RmlUi and the shader tools, build the shaders, the
library, the install and the documentation, and give ports `SonarDecomp.cmake`, `SonarPort.cmake` and
`SonarProfile.cmake`. `cmake/scripts/` holds the checks that tests and build steps run.

Every test belongs to a tier, and a build runs the tiers in `SONAR_TEST_TIERS`. A module's unit tests sit in its own
`tests/` folder, the rest in `tests/`. [sonarlib's own tests](testing.md#sonarlibs-own-tests) says which preset runs
which tier, and [Building and packaging](building.md) lists the dependencies and options.
