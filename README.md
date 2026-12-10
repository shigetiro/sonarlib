# sonarlib

> **Early development.** sonarlib is at 0.x and under active development. The API and ABI are not stable and change as
> needed, with no compatibility promise before 1.0.

sonarlib is a native C11 runtime library for ports of decompiled games. A port compiles the game's own decompiled code
natively and links sonarlib where the game called the console: graphics, windows, audio, input, networking, files and
saves, threads, and timing. It targets GameCube games today, with Switch 1 and Switch 2 next, and runs on both modern
desktop GPUs and legacy fixed-function consoles.

## No GX, no TEV, no emulation

There are two usual ways to run a GameCube game natively or on PC. An emulator runs the console hardware and sees only
memory and raw command streams, never the game's objects. A GX translation layer compiles the game's code but replays
the console's GX state machine and TEV stages every frame with vertices already multiplied by the camera.

sonarlib does neither. A port replaces the game's rendering at its seams, where the game calls its middleware or GX,
and after that nothing of GX runs:

- **Kits compile assets once.** Middleware kits (`jsys`, `ninja`, `emu64`, `musyx`, `jaudio`, `dolphin_sdk`, `avetcp`)
  compile display lists, shapes, and model trees into core meshes, textures, and materials once, then record instances
  each tick.
- **Materials lower directly to the target.** On modern GPUs, each TEV material lowers through sonarlib's typed IR to a
  dedicated vertex and fragment shader emitted directly to SPIR-V, GLSL, or MSL (with no bundled shader compiler).
  Materials compute in floats by default; `sonar.video.exact_materials` reproduces GX's 8-bit integer steps.
- **One frame a tick.** The game runs at its original tick rate and records one scene frame per tick—views, cameras,
  transforms, object identities, materials, lights, and target copies. Modern GPUs blend consecutive frames in a single
  compute dispatch so the display runs smoothly at 60, 144, or 1000 fps without extra game ticks. The same scene data
  powers widescreen, independent HUD scaling, resolution scaling, antialiasing, lighting, shadows, and reflections—or
  the `original` preset to turn enhancements off.

## Render sinks

Every recorded frame goes to a sink:

- **Modern GPU sink (`GpuSink`).** Draws on SDL_GPU (Vulkan on Linux; Direct3D 12 and Metal build targets) or the
  built-in OpenGL 4.3/3.3 Core and OpenGL ES 3.1/3.0 backend (`SL_GPU_BACKEND_GL`). Uploads each tick once, batches
  order-independent draws into instanced calls, caches compiled pipelines across runs, and optionally supports
  ray-traced shadows and reflections on Vulkan (`SONAR_SDL3_RAYS`).
- **Fixed-function sink (`FixedSink`).** Shared zero-shader, zero-FBO renderer (`SL_GPU_BACKEND_GL1`) for desktop GL 1.2
  testing and legacy consoles (Dreamcast KOS + GLdc, plus PSP, PS Vita, GameCube/Wii, 3DS, and PS2 targets). Preserves
  native triangle strips, buckets Opaque -> Punch-Through -> Translucent draws, packs textures into 16-bit formats
  (`RGB565`, `RGB5A1`, `RGBA4444`), handles CPU skinning and morphing, and renders the RmlUi overlay directly over the
  backbuffer (`FixedUiRenderer`).
- **Null sink (`NullSink`).** Runs the same frames headlessly with no GPU and hashes every frame for deterministic
  testing, input replays, and parity checks.

## Kits and formats

| Layer | Modules |
|---|---|
| **Core** | Render, window, input, exact/high-quality audio mixer, networking, virtual filesystem & packages, saves, settings, RmlUi overlay, OS/clock/threads, memory arenas & auxiliary RAM |
| **Kits** | `dolphin_os`, `dolphin_sdk`, `vi`, `pad`, `card`, `jsys`, `jaudio`, `musyx`, `ninja`, `emu64`, `avetcp` |
| **Formats** | `gx`, `disc`, `card`, `prs`, `afs`, `sfd` |
| **Tools** | `sl_port.py` (host64/layout/convert rewrites, census, pun & symbol checks), `sl-capture` (Dolphin reference capture & trace diffing), `sl-seam-audit`, `sl-symbols`, `sl-dump-compare` |

## Measured on Animal Crossing

The modern renderer's speed work was measured on an Animal Crossing port on Linux (RTX 3090, offscreen 2560 × 1369):

| Metric | Before | After |
|---|---|---|
| Uncapped title demo | 3,012 fps | 5,745 – 5,921 fps |
| At 1,000 fps (all threads) | 34% of one core | 15 – 16% of one core |
| At 1,000 fps (GPU frame) | 166 µs | 109 – 113 µs |

Switching TEV evaluation from 8-bit integer steps to floats cut GPU instructions by 64% in a town walk (5,336 -> 6,436
fps uncapped; 163 -> 315 fps on two-thread CPU lavapipe at 640 × 480). After optimization, a town walk uses ~7% of one
core at 120 fps and ~13% at 1,000 fps (~80 µs GPU frame).

## Try it

Requirements: 64-bit Linux (the primary tested host) with a Vulkan or OpenGL GPU, CMake 3.25+, Ninja, GCC or Clang
(C11 and C++20), and Python 3. SDL 3.4, FreeType, and shader tools are used from the system when installed, or fetched
as pinned releases.

```sh
git clone https://github.com/zeroz41/sonarlib.git
cd sonarlib
cmake --preset dev
cmake --build --preset dev
ctest --preset dev             # headless tests; no window opens
./build/dev/examples/first     # smooth interpolated window example
```

For ray-traced shadows and reflections on Vulkan, configure with `-DSONAR_SDL3_RAYS=ON`. For the zero-shader legacy
profile or Dreamcast SH-4 cross-compilation, use `--preset legacy-gl1` or `--preset dreamcast-kos` (see
[Building](docs/building.md)).

To see a full game running on sonarlib, check out [pre:burst](https://github.com/zeroz41/re-burst), a native port of
*Phantasy Star Online Episode I & II Plus* targeting PC and Sega Dreamcast.

## Use it in a port

```cmake
find_package(sonarlib REQUIRED)      # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

The public API is C11 under `<sonar/...>`. Start with [Why sonarlib](docs/why-sonarlib.md),
[Getting started](docs/getting-started.md), and [Porting a game](docs/porting.md).

## Status

- **Game targets.** GameCube is supported with SDK and middleware kits (`dolphin_sdk`, `jsys`, `jaudio`, `musyx`,
  `ninja`, `emu64`, `avetcp`). Switch 1 and Switch 2 are planned next.
- **Ports.** *Animal Crossing* and *Phantasy Star Online Episode I & II Plus* (`pre:burst`, offline, online, and Sega
  Dreamcast) run on sonarlib.
- **Platforms & backends.** Tested on 64-bit Linux (Vulkan, OpenGL 3.3+/GLES 3.0+, and OpenGL 1.2 fixed-function) and
  Sega Dreamcast (KallistiOS + GLdc, stock 16 MB hardware). Windows (Direct3D 12), macOS (Metal), 32-bit PC hosts, and
  other legacy consoles are configured build targets and still being validated.

## Documentation

Guides live in [`docs/`](docs/README.md). Public headers carry Doxygen comments; with Doxygen 1.10+,
`cmake --build --preset dev --target docs` generates HTML documentation in `build/dev/docs/html`.

## License

sonarlib is licensed under the GNU General Public License, version 3 or (at your option) any later version—see
[LICENSE](LICENSE). Ports linking sonarlib must be distributed under GPLv3-compatible terms. sonarlib contains no
proprietary console code or game data; players build ports from their own copies of games. Third-party dependencies
keep their own licenses—see [third_party/README.md](third_party/README.md).
