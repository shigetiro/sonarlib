# sonarlib

> **Early development.** sonarlib is at 0.x and hard development work is still going on. The API and ABI are not
> stable: they change whenever the work needs them to, with no compatibility promise before 1.0. Expect breakage
> between versions.

sonarlib is a native runtime library for PC ports of decompiled games. A port compiles the game's own decompiled code
for the PC and links sonarlib where the game used the console: graphics, windows, audio, input, files and saves,
threads and timing. It targets GameCube games first; Switch 1 and Switch 2 games are next.

## No GX, no TEV, no emulation

There are two usual ways to play a GameCube game on a PC. An emulator runs the console: it sees memory and the GPU's
command stream, never the game's objects. A port on a GX translation layer compiles the game's code but keeps its
graphics calls and translates them as they come, every frame: the console's GX state machine, its vertex formats and
TEV stages, replayed on a modern GPU, with matrices already multiplied by the camera.

sonarlib does neither. A port replaces the game's rendering at its seams, where the game calls its graphics middleware
or GX, and after that nothing of GX runs: no GX state machine, no TEV interpreted.

- **Kits compile the game's graphics once.** A kit takes the place of a middleware's hardware-facing code, such as
  JSystem's, emu64's or Ninja's. It compiles the display lists, shapes and model trees the middleware draws from into
  models, textures and materials once, and each tick records instances of them.
- **Each material gets shaders of its own.** A TEV material is lowered to the library's own typed IR, and from that to
  a vertex and a fragment shader that read, pass and sample only what that material uses. sonarlib writes the SPIR-V
  itself; no shader compiler ships with it. Materials compute in floats; `sonar.video.exact_materials` computes them in
  GX's 8-bit steps instead, for the console's exact colors.

## One frame a tick

The game's code runs once a tick, at the console's rate. Each tick records one frame of the whole scene: its views with
their cameras, every object's world transform and identity, the materials, the lights and the copies between targets.
The library knows what each thing is and where the camera stands, which an emulator or a translation layer can only
rebuild with code for each game.

Each image the display shows is made from the two latest frames, blended on the GPU in one compute dispatch. The game
ticks at its own rate and the display runs at 60, 144 or 1000 fps, with no game code run for an image. The same frames
give every port widescreen, any window size, a HUD scaled apart from the 3D view, resolution scaling and antialiasing,
lighting, shadows and reflections, each with an off switch: the `original` preset turns them all off for the console's
look.

## The GPU sink

A frame goes to a sink. The GPU sink draws it on SDL_GPU, Vulkan today:

- A tick's records are written to the GPU once, not again for each image.
- An image is one command buffer, submitted once. When the window shows the main target pixel for pixel with no post
  effect, the main pass draws straight into the window's image.
- Order-independent draws that differ only in their transforms are drawn as instances of one draw.
- The pipelines a run made are listed, with the driver's compiled pipelines beside them, and made again at the next
  start, so later runs draw with native shaders from their first frames.

The null sink takes the same frames with no GPU and hashes them. Runs are deterministic: tests, recorded input replayed
and frame and state hashes run headless and give the same result each time.

For legacy fixed-function consoles (Dreamcast KOS + GLdc, GameCube/Wii opengx, PSP pspgl, 3DS picaGL, PS2 ps2gl,
PS Vita vitaGL) and desktop OpenGL 1.2 testing (`SL_GPU_BACKEND_GL1` / `SONAR_GPU_BACKEND=gl1`), sonarlib also provides
a shared fixed-function sink (`FixedSink`) that draws directly to the backbuffer with zero FBOs and zero shaders,
preserves native triangle strips (`SL_PRIMITIVE_TRIANGLE_STRIP`), buckets draws into Opaque → Punch-Through →
Translucent passes, packs textures into 16-bit console formats (`RGB565`, `RGB5A1`, `RGBA4444`), supports hardware
antialiasing (`SL_RENDER_FEATURE_MSAA`), and keeps the full RmlUi overlay working via `FixedUiRenderer` with optional
compact console fonts (`SONAR_UI_COMPACT_FONTS`).

## Measured on Animal Crossing

A port of Animal Crossing runs on sonarlib, and the renderer's speed work was measured on it: on an RTX 3090 on
Linux, rendered offscreen at 2560 × 1369. A window on a desktop also pays for the compositor, so it reads lower.

- **The interpreter.** Before materials got shaders of their own, a general shader that interpreted TEV took about half
  of the GPU's time for each pixel.
- **The frame's cost,** in the title's demo, before and after the steps that cut it:

  | | Before | After |
  |---|---|---|
  | Uncapped | 3012 fps | 5745 to 5921 fps |
  | At 1000 fps, every thread | 34% of a core | 15 to 16% of a core |
  | At 1000 fps, the GPU | 166 µs a frame | 109 to 113 µs a frame |

- **Floats instead of GX's 8-bit steps,** in a walk through the town played from a save: 64% fewer GPU instructions
  issued, the GPU's frame at 1000 fps from 95.3 µs to 80.9, uncapped from 5336 fps to 6436, and on lavapipe, Mesa's
  Vulkan driver on the CPU, run on two threads at 640 × 480 to stand for a weak device, from 163 fps to 315.
- **After the speed work,** the town walk takes about 7% of one core at 120 fps and 13% at 1000 fps, every thread
  together, and the GPU about 80 µs a frame at 1000 fps.

## Try it

You need 64-bit Linux, the only host tested so far, with a Vulkan GPU, plus CMake 3.25 or newer, Ninja, GCC or
Clang (C11 and C++20) and Python 3. SDL 3.4, RmlUi, FreeType and the shader tools come from the system when found;
otherwise the build downloads pinned releases.

```sh
git clone https://github.com/zeroz41/sonarlib.git
cd sonarlib
cmake --preset dev
cmake --build --preset dev
ctest --preset dev             # the tests run headless; no window opens
./build/dev/examples/first     # a window with a quad moving across it, smooth at your display's rate
```

Ray-traced shadows need SDL built from source with sonarlib's patches: configure with `-DSONAR_SDL3_RAYS=ON`.
[Building](docs/building.md) lists the other options and presets.

To see a game running on it, build [pre:burst](https://github.com/zeroz41/project-osp), a port of Phantasy Star
Online Episode I & II Plus for the GameCube.

## Use it in a port

```cmake
find_package(sonarlib REQUIRED)      # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

The API is C11, included as `<sonar/...>`. Start with [Why sonarlib](docs/why-sonarlib.md) and
[Getting started](docs/getting-started.md), then [Porting a game](docs/porting.md).

## Status

- **Games.** GameCube, with kits for the Dolphin SDK and for middleware: JSystem, JAudio, MusyX, Ninja, emu64 and
  AVE-TCP. The library is designed for Switch 1 and Switch 2 games too, but has no Switch kits yet.
- **Ports.** Animal Crossing's port runs on it, and pre:burst is playable offline. More ports are being brought up.
- **Hosts.** Tested on 64-bit Linux with Vulkan. Windows, macOS, 32-bit hosts, Direct3D 12 and Metal are targets of
  the build but are not tested; on Direct3D 12 and Metal a slower general shader draws every material for now. OpenGL
  and more hosts come later.

## Documentation

The guides are in [`docs/`](docs/README.md). The API reference is the public headers' comments; with Doxygen 1.10 or
newer, `cmake --build --preset dev --target docs` writes both as HTML to `build/dev/docs/html`.

## License

sonarlib is licensed under the GNU General Public License, version 3 or (at your option) any later version. See
[LICENSE](LICENSE). A port that links it must be distributed under GPLv3-compatible terms. sonarlib contains no
Nintendo code or data: each player builds a port from their own copy of the game. Third-party code keeps its own
license: see [third_party/README.md](third_party/README.md).
