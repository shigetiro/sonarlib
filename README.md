# sonarlib

sonarlib is a native runtime library for ports of decompiled GameCube games. A port compiles the decompilation's game
code natively for a little-endian host, 32-bit or 64-bit. Where the game drew through the console's GPU, in its
middleware and in the game files that call GX, the port puts seams that draw with sonarlib's own renderer. The console
SDK's other functions, for the OS, video, pads, memory card and disc, are defined once by a kit on sonarlib's modules.
Through them the game uses sonarlib for graphics, windows and displays, audio, input, files and saves, threads and
time.

The library keeps the behavior a game can observe: what it computes, what it reads back, and when its waits and
callbacks complete. How it produces that behavior is its own choice, and it is not a translation or emulation layer.
It replays none of the console's machinery: no GX state machine runs per draw, no FIFO stream is parsed, and the game
owns no vsync loop. Console data and the middleware's geometry are converted once into the library's own textures,
meshes, materials and models, and each tick records instances of them. Each of the game's materials is compiled into
GPU shaders of its own.

Because the library owns the clock, the threads and the frame, every port gets the same features as library code:

- simulation decoupled from rendering, with interpolation to any frame rate and motion vectors;
- render resolution independent of the window, with render scale and dynamic resolution;
- any window size and aspect ratio, with the 3D view widened and the HUD anchored and scaled apart from it;
- multisampling, supersampling, FSR 1 and SMAA;
- bloom, ambient occlusion, dynamic lighting and shadows;
- texture packs in Dolphin's format;
- an in-game settings overlay;
- input recording and replay, deterministic headless runs, and state hashes and dumps;
- saves in a modern store that still imports and exports original memory card files.

Every enhancement has a `sonar.*` setting. With it off, the port draws, sounds and runs as the original did, which
also makes the port cheaper to run on weaker hosts.

## Status

sonarlib is in early development, at version 0.x. It is developed and tested on 64-bit Linux. Windows, macOS and
32-bit hosts are targets of the build but are not tested yet.

Rendering runs on SDL_GPU, and only its Vulkan backend is tested. The material compiler writes SPIR-V only. Until
it writes the other backends' shaders, a slower general shader, which runs a material's stages at every pixel, draws
every material on Direct3D 12 and Metal, and on Vulkan draws a material while its own shaders are compiled in the
background. The general shader is an interpreter, which goes against the library's design: it is a temporary fallback,
planned for removal once the compiler covers every backend, after which a material waits for its own shaders. An
OpenGL backend, with fewer features, is planned.

The kits cover GameCube games. The library is designed for Switch and Switch 2 games as well, but there are no Switch
kits yet, since no Switch decompilation is far enough along to port.

Until 1.0, any minor release may change the API and the ABI; the [changelog](CHANGELOG.md) lists each change. From
1.0 on, sonarlib follows [semantic versioning](https://semver.org) for both.

Animal Crossing's port runs on it, and its tests compare frames with Dolphin's, replay recorded input and check state
hashes. Ports of Phantasy Star Online and Twilight Princess are being brought up on it.

## What is in it

| Directory | Contents |
|---|---|
| `include/sonar/`, `src/core/` | **core**, the native API: runtime and clock, windows, render, audio, input, files and saves, threads and the console CPU model, settings, the overlay, logging |
| `src/base/` | Allocation, handles, jobs, math, time and hashing, shared by every module |
| `src/gpu/`, `src/platform/` | The private backends on SDL3 and SDL_GPU (Vulkan, Direct3D 12, Metal) |
| `formats/` | Console data formats: GX textures, display lists and materials, Dolphin's FIFO logs (`gx`); GameCube disc images (`disc`); memory card images and GCI files (`card`) |
| `kits/` | Middleware and SDK replacements shared across games: the Dolphin SDK's OS (`dolphin_os`), video (`vi`), pad (`pad`) and memory card (`card`) libraries on sonarlib's modules, and the glue that defines the SDK's functions other than GX under their own names on them (`dolphin_sdk`); Animal Crossing's emu64 (`emu64`) and JSystem's J2D, fonts and display (`jsys`), which compile their middleware's data for the native renderer; JAudio (`jaudio`) and MusyX's hardware layer (`musyx`) on sonarlib's audio |
| `gx-frontend/` | A GX front end used by the tests and as a porting aid; a player's build does not link it |
| `shaders/` | The library's HLSL shaders, compiled at build time to SPIR-V, to MSL, and to DXIL where DXC is installed; GLSL and ESSL are generated too, for the planned OpenGL backend |
| `tools/` | Host tools: the asset importer, disc and card tools, state dump comparison, the seam audit, symbol and port helpers |
| `examples/` | Whole programs on the stable API, which the tests run headless |
| `tests/` | Unit, synthetic, GPU and package tests |

The public API is C11, so C and C++ game code call it directly. Functions are named `sl_<module>_<verb>`, objects are
handles, and creation takes a descriptor struct in which a zeroed field means the default.

## Building

You need CMake 3.25 or newer, a C11 and C++20 compiler (GCC, Clang or MSVC) and Python 3. SDL 3.4, RmlUi, FreeType
and the shader tools are used from the system when CMake finds them; otherwise the build downloads pinned releases,
checked by SHA-256, and builds them.

```sh
cmake --preset dev               # Debug; `release` is RelWithDebInfo
cmake --build --preset dev
ctest --preset dev
```

[Building and packaging](docs/building.md) lists the options and presets, the CMake package and its targets, the
shared library `libsonar`, the host tools and profile-guided builds.

## Using it

A port uses sonarlib as an installed CMake package or as a subdirectory, and links only the modules it uses:

```cmake
find_package(sonarlib REQUIRED)      # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

Every header is included as `<sonar/...>`; `sonar/sonar.h` starts and stops the library. The headers under
`sonar/dev/` are a development API for tests and tools, are not installed, and are outside the version promise.
[`examples/`](examples) holds whole programs on the stable API: [`first`](examples/first/main.c), the program of
[Getting started](docs/getting-started.md#a-first-program), in callback mode;
[`game_thread`](examples/game_thread/main.c), the game-thread mode a source port runs; and
[`saves`](examples/saves/main.c), files and the save store.

## Documentation

The guides are in [`docs/`](docs/README.md): start with [Getting started](docs/getting-started.md) and
[Porting a game](docs/porting.md). The API reference is the public headers' comments. Where Doxygen 1.10 or newer is
installed, `cmake --build --preset dev --target docs` writes the guides and the reference as HTML to
`build/dev/docs/html`.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

sonarlib is licensed under the GNU General Public License, version 3 or (at your option) any later version. See
[LICENSE](LICENSE). A port that links it must be distributed under GPLv3-compatible terms. sonarlib contains no
Nintendo code or data: each player builds a port from their own copy of the game.

Third-party code in `third_party/` and in the downloaded dependencies keeps its own license and notices:

- xxHash: BSD 2-Clause.
- SMAA: MIT.
- basis_universal's transcoder: Apache 2.0.
- Figtree and JetBrains Mono: SIL Open Font License 1.1.
- Lucide's icons: ISC.
- SDL3: zlib. Built from source, it is patched with sonarlib's fixes and pipeline cache, and with `SONAR_SDL3_RAYS`
  its ray queries (`third_party/sdl3/patches`), altered source marked as such in each file it adds or changes.
- RmlUi: MIT.
- FreeType: the FreeType License.
- glslang, SPIRV-Cross, SPIRV-Headers and SPIRV-Tools: the build only.

The FSR 1 shaders are adapted from AMD's FidelityFX SDK (MIT), and the ambient occlusion from Intel's XeGTAO (MIT),
with their notices kept in the sources.
