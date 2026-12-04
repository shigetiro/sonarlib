# sonarlib

> **Early development.** sonarlib is at 0.x and hard development work is still going on. The API and ABI are not
> stable: they change whenever the work needs them to, with no compatibility promise before 1.0. Expect breakage
> between versions.

sonarlib is a native runtime library for PC ports of decompiled games. A port compiles the game's own decompiled code
for the PC and links sonarlib where the game used the console: graphics, windows, audio, input, files and saves,
threads and timing. It targets GameCube games first; Switch 1 and Switch 2 games are next.

## Why use it

- **Native, not emulated.** Nothing of the console's hardware is emulated or translated. The game's models, textures
  and materials are converted once and drawn by the library's own renderer, each material with shaders of its own,
  so a port costs little CPU and GPU time.
- **Every port gets the same features.** The library owns the clock, the frame and the window, so each port gets:
  - any frame rate, with the game's ticks interpolated;
  - any window size and aspect ratio, with widescreen and a HUD scaled apart from the 3D view;
  - render scale, MSAA, supersampling, SMAA and FSR 1;
  - bloom, ambient occlusion, dynamic lights, shadows (shadow maps or ray traced) and reflections;
  - texture packs in Dolphin's format;
  - an in-game settings overlay.
- **The original stays one setting away.** Every enhancement has an off switch, and the `original` preset turns them
  all off, for the console's look and for weaker machines.
- **Tools for decomp projects.** Deterministic headless runs, input recording and replay, state hashes, sanitizer
  builds, disc and memory card tools, and saves that import and export the console's memory card files.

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

The API is C11, included as `<sonar/...>`. Start with [Getting started](docs/getting-started.md), then
[Porting a game](docs/porting.md).

## Status

- **Games.** GameCube, with kits for the Dolphin SDK and for middleware: JSystem, JAudio, MusyX, Ninja, emu64 and
  AVE-TCP. The library is designed for Switch 1 and Switch 2 games too, but has no Switch kits yet.
- **Ports.** A port of Animal Crossing runs on it, and pre:burst is playable offline. More ports are being brought up.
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
