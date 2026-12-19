# Building and packaging

This page covers building sonarlib and adding it to a port's build: what the build needs, its presets and options,
the package's targets, the shared library, the host tools and profile-guided builds.

## What the build needs

The build needs CMake 3.25 or newer, a C11 and C++20 compiler, a little-endian host (big-endian hosts are refused at
configure) and Python 3. `sonar::legacy`, which a port's game units compile with, needs GCC or Clang; it does not
support MSVC or clang-cl. A port's rewrite tools need Python 3.11 with libclang's Python bindings.

sonarlib is tested only on 64-bit Linux with Vulkan. Windows, macOS, 32-bit, Direct3D 12 and Metal are build targets
but untested.

The build, the tests and the tools are CMake, C++ and Python, with no shell scripts. `sl-symbols`, `sl-dump-compare`
and `sl_port.py census` read ELF objects. `sl-capture` builds on every host, but its Dolphin and trace parts are
POSIX-only.

### Dependencies

SDL 3.2 (or newer), FreeType and the shader tools (glslang and SPIRV-Tools) come from the system when CMake finds them. Otherwise,
and always for RmlUi, SPIRV-Headers and SPIRV-Cross, the build downloads pinned releases, checks each by SHA-256 and
builds them. `SONAR_FETCH_SDL3`, `SONAR_FETCH_RMLUI`, `SONAR_FETCH_FREETYPE` and `SONAR_FETCH_SHADER_TOOLS` turn the
downloads off. DXC, for Direct3D 12's shaders, is used when installed and never downloaded.

SDL built from source carries sonarlib's patches from `third_party/sdl3/patches`. Two fix SDL_GPU's Vulkan backend: it
defragments memory only while no other command buffer is being recorded, and it keeps a pipeline cache the application
saves and gives back on the next run ([Pipeline cache](file-formats.md#pipeline-cache)). The other two add ray queries
and apply only with `SONAR_SDL3_RAYS`, which always builds SDL from source. An installed SDL has none of them, so a
build on one keeps no pipeline cache of its own and relies on the driver's.

## Building sonarlib

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The presets in `CMakePresets.json` build into `build/<preset>`:

| Preset | What it builds |
|---|---|
| `dev` | Debug, with the default compiler |
| `release` | RelWithDebInfo |
| `asan`, `tsan` | `dev` with AddressSanitizer and UndefinedBehaviorSanitizer, or ThreadSanitizer |
| `gpu`, `asan-gpu` | `dev` or `asan` with the GPU test tier, which needs a GPU |
| `corpus` | `gpu` with the corpus tier, which needs `SONAR_CORPUS_DIR` |
| `dolphin` | `dev` with the Dolphin tier, which needs `SONAR_DOLPHIN_BUILD`, a build of Dolphin |
| `shared` | `dev` as the shared library, with a test of its install |
| `ci-gcc`, `ci-clang`, `ci-msvc` | RelWithDebInfo with one compiler, warnings as errors |
| `ci-macos` | macOS Apple Clang with MSL shaders for Metal, warnings as errors |
| `ci-windows-dx12`, `ci-windows-clang` | Windows MSVC or Clang with DXIL shaders for Direct3D 12, warnings as errors |
| `legacy-gl1` | Legacy console profile on host: fixed-function sink, zero shaders, zero SDL3, compact RmlUi fonts |
| `dreamcast-kos` | Sega Dreamcast SH-4 cross-compile via `cmake/toolchains/dreamcast-kos.cmake` (KallistiOS PowerVR2 PvrDriver + RmlUi) |

To build for Sega Dreamcast on any host machine without installing KallistiOS locally, run an ephemeral container using
the official multi-arch (`amd64` / `arm64`) KallistiOS toolchain image:

```sh
podman run --rm --userns=keep-id -v "$PWD:/ws" -w /ws docker.io/kallistios/dc-kos-toolchain:latest bash -c \
  "cmake --preset dreamcast-kos && cmake --build --preset dreamcast-kos -j\$(nproc) && \
   mkdcdisc -N -e build/dreamcast-kos/examples/console_first.elf -o build/dreamcast-kos/examples/console_first.cdi -n SONARLIB"
```

The options a port's builder is most likely to set:

| Option | Default | Effect |
|---|---|---|
| `SONAR_TARGET_CONSOLE` | `none` | Legacy console SDK target: `none`, `dreamcast`, `psp`, `vita`, `gamecube`, `wii`, `3ds`, or `ps2` |
| `SONAR_GPU_PROFILE` | `modern` | `modern` (GpuSink + FixedSink), `legacy` (FixedSink only, zero shaders), or `both` |
| `SONAR_WITH_BASISU` | `ON` (`OFF` on `legacy`) | Build the `basis_universal` BC7 texture transcoder (skipped on legacy consoles to save >1 MB of RAM) |
| `SONAR_WITH_SDL3` | `ON` | `OFF` builds a headless or console library without SDL3 |
| `SONAR_WITH_GL` | `ON` | Backup OpenGL 3.3 Core / GLES 3.0 GPU backend (`SL_GPU_BACKEND_GL`, fallback for `ANY`) |
| `SONAR_WITH_SHADERCROSS` | `AUTO` | Use an installed `SDL3_shadercross` for runtime SPIR-V to DXIL/MSL conversion in `sdlgpu` |
| `SONAR_WITH_UI` | `ON` | The overlay, on RmlUi (works on both modern `GpuSink` and legacy FBO-less `FixedSink`) |
| `SONAR_UI_COMPACT_FONTS` | `OFF` (`ON` on consoles) | Embed only Figtree Regular, Bold and Lucide icons (saves ~383 KB of RAM/ROM on legacy consoles) |
| `SONAR_SDL3_RAYS` | `OFF` | Ray-traced shadows on Vulkan: SDL from source with the ray patches, and ray shaders |
| `SONAR_BUILD_SHARED` | `OFF` | One shared library, `libsonar`, in place of the static libraries |
| `SONAR_TEST_TIERS` | `unit;synthetic` | The test tiers to run: `unit`, `synthetic`, `gpu`, `corpus`, `port`, `dolphin` |
| `SONAR_PROFILE` | `OFF` | A profile-guided build: `GENERATE` or `USE` |

`CMakeLists.txt` declares the rest, such as `SONAR_BUILD_TOOLS` and the shader formats, each with its description.

## Adding sonarlib to a port's build

A port uses sonarlib as an installed package or as a subdirectory, with the same target names either way:

```cmake
find_package(sonarlib 0.3 REQUIRED)    # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

`cmake --install build/release --prefix /opt/sonarlib` installs the package, and a port's build finds it through
`CMAKE_PREFIX_PATH`. Before 1.0, `find_package` accepts only the same minor version, and `sl_init` fails with
`SL_ERROR_VERSION_MISMATCH` when the headers a port was built with do not match the library it runs on. Any minor
release may change the API and the ABI until 1.0.

### The targets

`sonar::sonar` is the whole library but for `sonar::legacy` and the AVE-TCP, Dolphin SDK and MusyX kits. A port can
link its parts instead: `sonar::base`, `sonar::core`, the formats (`sonar::fmt_gx`, `fmt_disc`, `fmt_card`, `fmt_prs`,
`fmt_afs`) and the kits (`sonar::kit_dolphin_os`, `kit_vi`, `kit_pad`, `kit_card`, `kit_jsys`, `kit_jaudio`,
`kit_emu64`, `kit_ninja`). [Kits and formats](kits-and-formats.md) says what each is.

`sonar::kit_dolphin_sdk`, `sonar::kit_musyx` and `sonar::kit_avetcp` define the names of the SDK and middleware they
stand in for, which are not sonarlib's API, so each is a static library in every build. `sonar::legacy` is what a
port's game units compile with: the console compiler's types, intrinsics and math names, the flags that keep the
simulation exact, and CodeWarrior's runtime helpers in `sonar::legacy_runtime`
([Types and compiler rules](porting.md#types-and-compiler-rules)). `sonar::import` is the generic half of a port's
asset importer, installed with the tools.

Every header is included as `sonar/...`: core's as `sonar/render.h` and its kind, the formats' under `sonar/fmt/`,
the kits' under `sonar/kit/` and `sonar::legacy`'s under `sonar/legacy/`. The development API under `sonar/dev/` and
the internal headers under `sonar/base/` are not installed and are outside the version promise.

## The shared library

With `SONAR_BUILD_SHARED`, base, core, the formats and the kits build into one shared library, `libsonar`, with the
platform and GPU backends, the shaders and RmlUi inside it. Its install keeps the static install's target names, so a
port's build works with either. `libsonar` exports only the functions the headers mark `SL_API`. Its file is versioned
`0.minor` before 1.0 (`libsonar.so.0.3`) and by the major version after. A build without CMake can use its pkg-config
file:

```sh
cc -o my_port main.c $(pkg-config --cflags --libs sonarlib)
```

The pkg-config file covers `libsonar` alone; the static kits, CodeWarrior's runtime and `sonar::legacy`'s compile
options come only with the CMake package. Where libabigail is installed, the `abi_check` test compares `libsonar`'s
binary interface with the last release's record in `abi/`.

## The host tools

With `SONAR_BUILD_TOOLS`, the package's `Tools` component holds the tools a port's build and its players run, each
answering `--help` and `--version`. `sl-schema` writes C converters between a console structure and the port's, from a
schema ([Schema files](file-formats.md#schema-files)). `sl-seam-audit` checks a port's units against its seam policy.
`sl-disc` shows, verifies and extracts disc images. `sl-card` moves saves between a port's save store and Dolphin's
card files. `sl-package` lists, verifies and extracts the packages a port's importer writes.

```cmake
find_package(sonarlib REQUIRED COMPONENTS Tools)
sonar_add_schema(my_port saves.schema PREFIX my_saves INCLUDES my_saves.h)
target_link_libraries(my_importer PRIVATE sonar::import)
```

`sonar_add_schema` runs `sl-schema` whenever the schema changes and adds the converters to the target.
`sonar_add_schema_check(test schema TARGET target)` adds a test that checks the schema against the target's debug
information with gdb's Python, and adds none where gdb is missing. A cross build takes the tools from a host install of
the same version, named by `SONARLIB_HOST_TOOLS_DIR`.

A port that builds sonarlib as a subdirectory also gets the functions in `cmake/SonarDecomp.cmake`,
`cmake/SonarPort.cmake`, `cmake/SonarShaders.cmake` and `cmake/SonarProfile.cmake`, which the package does not
install: `sonar_port_read`, `sonar_decomp_add_units` and the other port functions ([The build](porting.md#the-build)),
`sonar_add_shaders` for a port's own shaders, and the profile functions below. Each is documented at its definition.

## Profile-guided builds

A profile-guided build compiles every target that links `sonar::base`, the library's and the port's, from counts of
the build's own runs:

1. Configure with `SONAR_PROFILE=GENERATE` and build. The programs write their counts into `SONAR_PROFILE_DIR`
   (`profile` in the build directory) as they run.
2. Run the training with `ctest -L profile_training`: the library's budget runs and the runs the port adds with
   `sonar_profile_training`, or marks with `sonar_profile_train_with`.
3. Configure the same build directory with `SONAR_PROFILE=USE` and build.

A port adds the runs its players make, such as play at a display's rate, or play's code goes undertrained. The
training runs with SDL's offscreen video and dummy audio, so nothing opens on the desktop or plays.
