# sonarlib

sonarlib is a native runtime library for ports of decompiled GameCube games. A port compiles the decompilation's game
code natively for a little-endian host, 32-bit or 64-bit, and replaces the console SDK and middleware at a small number
of seam files. Through those seams the game uses sonarlib for graphics, windows and displays, audio, input, files and
saves, threads and time.

The library keeps the behavior a game can observe: what it computes, what it reads back, and when its waits and
callbacks complete. How it produces that behavior is its own choice. It replays none of the console's machinery: no
GX state machine runs per draw, no FIFO stream is parsed, and the game owns no vsync loop. Console data and the
middleware's geometry are converted once into the library's own textures, meshes, materials and models, and each tick
records instances of them.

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

Rendering runs on SDL_GPU, and only its Vulkan backend is tested. The material compiler writes SPIR-V only, so on
Direct3D 12 and Metal every material would draw through the slower general shaders. An OpenGL backend, with fewer
features, is planned.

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
| `kits/` | Middleware and SDK replacements shared across games: the Dolphin SDK's OS (`dolphin_os`), video (`vi`) and pad (`pad`) libraries, the SDK's functions under their own names (`dolphin_sdk`), the memory card (`card`), Animal Crossing's emu64 (`emu64`), JSystem's J2D, fonts and display (`jsys`), JAudio (`jaudio`) |
| `gx-frontend/` | A GX front end used by the tests and as a porting aid; a player's build does not link it |
| `shaders/` | The library's HLSL shaders, compiled at build time to SPIR-V, to MSL, and to DXIL where DXC is installed; GLSL and ESSL are generated too, for the planned OpenGL backend |
| `tools/` | Host tools: the asset importer, disc and card tools, state dump comparison, the seam audit, symbol and port helpers |
| `examples/` | Small programs that use the library; the tests run them |
| `tests/` | Unit, synthetic, GPU and package tests |

The public API is C11, so C and C++ game code call it directly. Functions are named `sl_<module>_<verb>`, objects are
handles, and creation takes a descriptor struct in which a zeroed field means the default.

## Building

You need:

- CMake 3.25 or newer;
- a C11 and C++20 compiler: GCC, Clang or MSVC;
- Python 3 for the shader tools and the tests, and Python 3.11 with clang's Python bindings for a port's layout tools;
- optionally libabigail, whose `abidw` and `abidiff` check the shared library's binary interface.

SDL 3.4, RmlUi, FreeType and the shader tools are used from the system when CMake finds them. Otherwise the build
downloads pinned releases, checked by SHA-256, and builds them.

```sh
cmake --preset dev               # Debug; `release` is RelWithDebInfo
cmake --build --preset dev
ctest --preset dev
```

Other presets add sanitizers (`asan`, `tsan`) or more test tiers (`gpu`, `corpus`, `dolphin`), and `shared` builds
the shared library and tests its install.

The main options:

| Option | Default | Effect |
|---|---|---|
| `SONAR_WITH_SDL3` | `ON` | Windows, displays, devices and the GPU; `OFF` builds a headless library |
| `SONAR_WITH_UI` | `ON` | The settings overlay, on RmlUi |
| `SONAR_BUILD_SHADERS` | `ON` with SDL3, tests or examples | The shader build and `sonar_add_shaders` |
| `SONAR_BUILD_TOOLS` | `ON` | The host tools: the package's `Tools` component and the development tools |
| `SONAR_BUILD_TESTS`, `SONAR_BUILD_EXAMPLES` | `ON` when top level | Tests and examples |
| `SONAR_INSTALL` | `ON` when top level | Install rules for the CMake package |
| `SONAR_BUILD_SHARED` | `OFF` | Build the shared library `libsonar`, which the install then has in place of the static libraries |
| `SONAR_FETCH_SDL3`, `SONAR_FETCH_RMLUI`, `SONAR_FETCH_FREETYPE`, `SONAR_FETCH_SHADER_TOOLS` | `ON` | Download a dependency the system lacks |

## Using it

A port uses sonarlib as an installed CMake package or as a subdirectory, and links only the modules it uses:

```cmake
find_package(sonarlib REQUIRED)      # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

`sonar::sonar` is the whole library at once: base, core, the format modules, the kits other than the Dolphin SDK kit,
and `sonar::import` when the tools are built.

sonarlib builds as static libraries. With `SONAR_BUILD_SHARED`, it builds one shared library, `libsonar`, and its
install has that in place of the static libraries, under the same target names, so a port's build does not change.
`libsonar` exports only the names the installed headers declare `SL_API`, which
[`abi/libsonar.exports`](abi/libsonar.exports) lists. Its file is versioned `0.<minor>` before 1.0, when each minor
release may change the ABI, and by the major version from 1.0. Where libabigail is installed, the `abi_check` test
compares `libsonar`'s binary interface with the record in [`abi/`](abi/), and fails on anything but additions while
the version stays. The Dolphin SDK kit stays a static library on top of it, and the `sonar/dev/` functions are only in
the static libraries. A shared install also has a pkg-config file for builds without CMake:
`pkg-config --cflags --libs sonarlib`. Shared builds are tested on Linux only; Windows and macOS shared builds are not
tested.

Every header is included as `<sonar/...>`:

| Include | Contents |
|---|---|
| `sonar/sonar.h` and `sonar/<area>.h` | core and base: `sonar.h` starts and stops the library; `runtime.h`, `window.h`, `render.h` (its parts in `sonar/render/`), `audio.h`, `input.h`, `fs.h`, `save.h`, `os.h`, `mem.h`, `settings.h`, `ui.h`, `log.h` and the rest each cover one area |
| `sonar/fmt/<format>/` | the format modules: `fmt/gx/`, `fmt/disc/`, `fmt/card/` |
| `sonar/kit/<kit>/` | the kits, such as `sonar/kit/pad/pad.h` and `sonar/kit/dolphin_os/dolphin_os.h` |
| `sonar/legacy/` | the console compiler's types, intrinsics and math library, which `sonar::legacy` puts before each of a port's game units |
| `sonar/dev/` | the headers of the test, measurement and porting tools: the render module's development controls, golden images, measurements, state hashes and dumps, render captures, Dolphin's FIFO logs and the GX front end. They are not installed, and the version promise does not cover them |

`cmake --install build/dev --prefix <dir>` installs the package. `find_package` takes a version too: before 1.0 it
accepts only the same minor version, from 1.0 the same major version. `sl_init` makes the same check between the
headers a port was built with and the library it runs on, and fails with `SL_ERROR_VERSION_MISMATCH` when they do not
agree. `sonar/version.h` has the version macros. [`examples/tick30`](examples/tick30) is a small
program that runs a game loop on the library: fixed ticks, input, a recorded frame, interpolation and state hashes.

The package's `Tools` component has the host tools a port's build and its players run, when sonarlib was built with
them:

```cmake
find_package(sonarlib REQUIRED COMPONENTS Tools)
sonar_add_schema(my_port saves.schema PREFIX my_saves INCLUDES my_saves.h) # runs sonar::sl-schema
target_link_libraries(my_importer PRIVATE sonar::import)
```

It adds the programs `sonar::sl-schema` (a schema of console structures into C converters), `sonar::sl-seam-audit`
(a port's seam policy against its translation units), `sonar::sl-disc` (disc images shown, verified and extracted),
`sonar::sl-card` (memory cards moved between a port's saves and Dolphin's) and `sonar::sl-package` (packages listed,
verified and extracted), and the functions `sonar_add_schema` and `sonar_add_schema_check` in `SonarTools.cmake`.
`sonar::import` (`sonar/import.h`), the generic half of a port's importer, installs with them. Each tool answers
`--help` and `--version`, and the version covers the tools' command lines and the functions' arguments as it covers the
headers. The tools run on the build machine, so a cross build takes them from a host install of the same version:
`SONARLIB_HOST_TOOLS_DIR` names that install's `lib/cmake/sonarlib`. No cross build has used it yet. With sonarlib as
a subdirectory, the same names and functions are there.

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
- SDL3: zlib.
- RmlUi: MIT.
- FreeType: the FreeType License.
- glslang, SPIRV-Cross, SPIRV-Headers and SPIRV-Tools: the build only.

The FSR 1 shaders are adapted from AMD's FidelityFX SDK (MIT), and the ambient occlusion from Intel's XeGTAO (MIT),
with their notices kept in the sources.
