# Building and packaging

This page is for anyone who builds sonarlib or adds it to a port's build: what the build needs, its presets and
options, the CMake package and its targets, the shared library, the host tools, profile-guided builds and the
documentation. [Getting started](getting-started.md) walks through a first port's build step by step.

## What the build needs

- CMake 3.25 or newer.
- A C11 and C++20 compiler: GCC, Clang or MSVC.
- A little-endian host, 32-bit or 64-bit. Big-endian hosts are refused at configure.
- Python 3 for the shader tools and the tests. A port's layout tools need Python 3.11 with clang's Python bindings.
- Optionally, libabigail's `abidw` and `abidiff`, which check the shared library's binary interface, and Doxygen 1.10
  or newer, which writes the documentation.

sonarlib is developed and tested on 64-bit Linux. Windows, macOS and 32-bit hosts are targets of the build but are not
tested yet.

The build, the tests and the tools are CMake, C++ and Python, with no shell scripts, so they run on each host. A few
need a particular one: `sl-symbols`, `sl-dump-compare` and `sl_port.py census` read ELF objects, on Linux;
`gpu_timestamps` is a Vulkan layer for Linux; `sl-capture dolphin` and `sl-capture trace` drive Dolphin through its
MemoryWatcher and pipe input, which Dolphin has on Linux and macOS only. On Linux the tests that run again on Mesa's
lavapipe find its driver in `/usr/share/vulkan/icd.d`, or where `-DSONAR_LAVAPIPE_ICD=<file>` names it.

### Dependencies

SDL 3.4, RmlUi, FreeType and the shader tools are taken from the system when CMake finds them. Otherwise the build
downloads pinned releases, checks each by SHA-256 and builds them:

| Dependency | Used for | From the system | Downloaded unless |
|---|---|---|---|
| SDL 3.4 or later | windows, displays, input and audio devices, and the GPU | when found | `SONAR_FETCH_SDL3=OFF` |
| RmlUi | the overlay, built as a private library | never | `SONAR_FETCH_RMLUI=OFF` |
| FreeType | the overlay's text | when found | `SONAR_FETCH_FREETYPE=OFF` |
| glslang 14 or later, SPIRV-Tools | compiling the HLSL shaders to SPIR-V | when found | `SONAR_FETCH_SHADER_TOOLS=OFF` |
| SPIRV-Headers, SPIRV-Cross | the material compiler, and SPIR-V to MSL, GLSL and ESSL | never | `SONAR_FETCH_SHADER_TOOLS=OFF` |
| DXC | DXIL shaders for Direct3D 12 | when found | never downloaded |

For a build without network access, `FETCHCONTENT_SOURCE_DIR_RMLUI` and `FETCHCONTENT_SOURCE_DIR_SPIRV_HEADERS` may
name local copies of the same releases. SDL built from source is a static library with only the subsystems sonarlib
uses, and it installs beside sonarlib. SDL built from source carries sonarlib's own patches from
`third_party/sdl3/patches`, applied to the pinned release in name order: its fixes to SDL always, and with
`SONAR_SDL3_RAYS`, which always builds SDL from source, the ray query patches (`*-rays-*`) too. An installed SDL lacks
them all. The first fix, `0003-gpu-vulkan-defrag-alone.patch`, lets SDL_GPU's Vulkan backend defragment its
memory only while no other command buffer is being recorded: SDL 3.4 moves resources in any submit, and a command
buffer recorded meanwhile, on any thread, writes into their old memory, lost. Against an installed SDL the renderer
keeps its own cover for the path where sonarlib met it, a frame drawn for its copies with no preparation beside it
([Copies](rendering.md#copies)); with SDL from source the `gpu_device` test checks the fix. The second,
`0004-gpu-sonar-pipeline-cache.patch`, gives a Vulkan device a pipeline cache that the application saves and gives
back on a later run ([Pipeline cache](file-formats.md#pipeline-cache)): without it, as against an installed SDL, the
renderer keeps none, and only the driver's own cache, where it has one, spares a start the compiling.

## Building sonarlib

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The presets in `CMakePresets.json` build into `build/<preset>`:

| Preset | What it builds |
|---|---|
| `dev` | Debug, with the default compiler. |
| `release` | RelWithDebInfo. |
| `asan` | `dev` with AddressSanitizer and UndefinedBehaviorSanitizer. |
| `tsan` | `dev` with ThreadSanitizer. |
| `gpu`, `asan-gpu` | `dev` or `asan` with the GPU test tier, which needs a GPU. |
| `corpus` | `gpu` with the corpus test tier, which needs `SONAR_CORPUS_DIR`. |
| `dolphin` | `dev` with the Dolphin test tier, which needs `SONAR_DOLPHIN_BUILD`, a build of Dolphin. |
| `shared` | `dev` as the shared library `libsonar`, which also tests its install. |
| `ci-gcc`, `ci-clang`, `ci-msvc` | RelWithDebInfo with one compiler, warnings as errors. |

## Options

| Option | Default | Effect |
|---|---|---|
| `SONAR_WITH_SDL3` | `ON` | The SDL3 backends: windows, displays, devices and the GPU. `OFF` builds a headless library. |
| `SONAR_WITH_UI` | `ON` | The overlay, on RmlUi. `OFF` builds no overlay. |
| `SONAR_BUILD_SHADERS` | `ON` with SDL3, tests or examples | The shader build and `sonar_add_shaders`. |
| `SONAR_SHADERS_MSL`, `SONAR_SHADERS_GLSL`, `SONAR_SHADERS_ESSL` | `ON` | Shaders for Metal, GL 3.3 and GLES 3.0, made from the SPIR-V. One that gathers texels, the ambient occlusion's depth pass, needs GL_ARB_texture_gather on GL 3.3 and GLES 3.1; without it the occlusion reads one pixel a texel. |
| `SONAR_SHADERS_DXIL` | `AUTO` | DXIL shaders for Direct3D 12, with an installed DXC: `AUTO` where one is found, `ON` or `OFF`. |
| `SONAR_BUILD_TOOLS` | `ON` | The host tools: the package's `Tools` component and the development tools. |
| `SONAR_BUILD_TESTS`, `SONAR_BUILD_EXAMPLES` | `ON` at the top level | sonarlib's tests and examples. |
| `SONAR_INSTALL` | `ON` at the top level | The install rules for the CMake package. |
| `SONAR_BUILD_SHARED` | `OFF` | One shared library, `libsonar`, in place of the static libraries. |
| `SONAR_FETCH_SDL3`, `SONAR_FETCH_RMLUI`, `SONAR_FETCH_FREETYPE`, `SONAR_FETCH_SHADER_TOOLS` | `ON` | Download a dependency the system lacks. |
| `SONAR_SDL3_RAYS` | `OFF` | Ray queries on Vulkan: SDL built from source with sonarlib's patches, and ray shaders. Needs `SONAR_FETCH_SDL3`. |
| `SONAR_WARNINGS_AS_ERRORS` | `OFF` | Compiler warnings fail the build. |
| `SONAR_TEST_TIERS` | `unit;synthetic` | The test tiers to run: `unit`, `synthetic`, `gpu`, `corpus`, `port` and `dolphin`. |
| `SONAR_PERF_BUDGETS` | `OFF` | The budget tests fail when a performance budget is exceeded. Needs an optimized build without sanitizers. |
| `SONAR_PROFILE` | `OFF` | A profile-guided build: `GENERATE` or `USE`. See [Profile-guided builds](#profile-guided-builds). |

## Adding sonarlib to a port's build

A port uses sonarlib as an installed CMake package or as a subdirectory, and links the modules it uses:

```cmake
find_package(sonarlib 0.3 REQUIRED)    # or add_subdirectory(sonarlib)
target_link_libraries(my_port PRIVATE sonar::core sonar::kit_dolphin_os sonar::kit_pad sonar::kit_vi)
```

`cmake --install build/dev --prefix /opt/sonarlib` installs the package; a port's build then finds it with
`CMAKE_PREFIX_PATH`. With sonarlib as a subdirectory, the same target names and functions are there.

### The targets

| Target | What it is |
|---|---|
| `sonar::sonar` | The whole stable library: everything below but `sonar::legacy` and the AVE-TCP, Dolphin SDK and MusyX kits. |
| `sonar::base` | Allocation, handles, jobs, math, time and hashing, which every module uses. |
| `sonar::core` | The native API: the runtime and clock, windows, rendering, audio, input, files and saves, threads, settings, the overlay and logging. |
| `sonar::fmt_gx`, `sonar::fmt_disc`, `sonar::fmt_card`, `sonar::fmt_prs`, `sonar::fmt_afs` | The console's data formats: GX textures, display lists and materials; disc images; memory card images and GCI files; Sega's PRS compression; CRI's AFS archives. |
| `sonar::kit_dolphin_os`, `sonar::kit_vi`, `sonar::kit_pad`, `sonar::kit_card` | The Dolphin SDK's OS, video, pad and memory card libraries, as native kits. |
| `sonar::kit_dolphin_sdk` | The SDK's functions under their own names. Always a static library. |
| `sonar::kit_jsys`, `sonar::kit_jaudio`, `sonar::kit_emu64`, `sonar::kit_ninja` | Middleware: JSystem's J2D, fonts and display; JAudio; a game's emu64 display list layer; Sega's Ninja and Ginja. |
| `sonar::kit_musyx` | MusyX's hardware layer under MusyX's names. Always a static library. |
| `sonar::kit_avetcp` | AVE-TCP, the broadband adapter's TCP/IP stack, under its own names on core's network. Always a static library. |
| `sonar::legacy` | What a port's game units compile with: the console compiler's extensions and intrinsics, the console math library's names, the flags that keep the simulation exact, and the compiler's runtime helpers. GCC and Clang only. |
| `sonar::legacy_runtime` | CodeWarrior's runtime helpers under their own names, which `sonar::legacy` links. Always a static library. |
| `sonar::import` | The generic half of a port's asset importer (`sonar/import.h`). With the tools only. |

[Kits and formats](kits-and-formats.md) describes the kits and formats, and [Porting a game](porting.md) when a port
links which.

### The headers

Every header is included as `sonar/...`:

| Include | Contents |
|---|---|
| `sonar/sonar.h` and one header per area | The core and base: `sonar/sonar.h` starts and stops the library; `sonar/runtime.h`, `sonar/window.h`, `sonar/render.h` (its parts in `sonar/render/`), `sonar/audio.h`, `sonar/input.h`, `sonar/fs.h`, `sonar/save.h`, `sonar/os.h`, `sonar/mem.h`, `sonar/settings.h`, `sonar/ui.h`, `sonar/log.h` and the rest each cover one area. |
| `sonar/fmt/...` | The format modules: `sonar/fmt/gx/`, `sonar/fmt/disc/`, `sonar/fmt/card/`, `sonar/fmt/prs/`, `sonar/fmt/afs/`. |
| `sonar/kit/...` | The kits, such as `sonar/kit/pad/pad.h` and `sonar/kit/dolphin_os/dolphin_os.h`. |
| `sonar/legacy/...` | The console compiler's types, intrinsics, math library and the C library's functions whose results differ from the host's, which `sonar::legacy` includes before each of a port's game units, and its runtime helpers (`sonar/legacy/runtime.h`). |
| `sonar/dev/...` | The development API of the test, measurement and porting tools: the render module's development controls, golden images, measurements, state hashes and dumps, render captures, Dolphin's FIFO logs and the GX front end. Not installed, and outside the version promise; see [Testing a port](testing.md). |

The headers under `sonar/base/` are the library's internal helpers, and are not installed either.

### Version checks

The version is one number, the project's, written into `sonar/version.h`. Three checks hold a port to the library it
was built for:

- `find_package` takes a version: before 1.0 it accepts only the same minor version, and from 1.0 the same major
  version.
- `sl_init` compares the headers the port was built with against the library it runs on, and fails with
  `SL_ERROR_VERSION_MISMATCH` when they do not agree.
- The shared library's file name carries its interface version (below).

Until 1.0, any minor release may change the API and the ABI, and `CHANGELOG.md` lists each change. From 1.0, sonarlib
follows [semantic versioning](https://semver.org) for both.

## The shared library

sonarlib builds as static libraries. With `SONAR_BUILD_SHARED` it builds one shared library, `libsonar`, which holds
base, core, the formats, the kits but the Dolphin SDK kit, and the private libraries they link (the platform and GPU
backends, the built-in shaders and the overlay's RmlUi). Its install has `libsonar` in place of the static libraries,
under the same target names, so a port's build works with either install unchanged.

- `libsonar` exports only the functions the installed headers mark `SL_API`. The development API under `sonar/dev/`
  is in the static libraries only.
- The Dolphin SDK kit stays a static library, built against `libsonar`. It defines the SDK's own names, which are
  the SDK's interface and not sonarlib's API, so `libsonar` does not export them.
- Its file is versioned `0.minor` before 1.0, when each minor release may change the ABI (`libsonar.so.0.3`), and by
  the major version from 1.0.
- Shared builds are tested on Linux only.

A port's build that does not use CMake finds the shared install with pkg-config:

```sh
cc -o my_port main.c $(pkg-config --cflags --libs sonarlib)
```

The pkg-config file covers `libsonar` alone: the Dolphin SDK kit, CodeWarrior's runtime and `sonar::legacy`'s compile
options are the CMake package's only.

### The binary interface check

Where libabigail is installed, the `abi_check` test compares `libsonar`'s binary interface with the record of the last
release in `abi/` (on ELF hosts, in a build with debug information). While the version stays the same, only additions
pass: new functions, new values at the end of an enum, and fields added at the end of a struct that may grow. A struct
may grow when its first field is `struct_size`, or when its comment says it may gain fields at its end. Another version
passes and prints what changed, and the release records a new baseline with the `abi_baseline` target. The `abi_exports`
test checks that `libsonar` exports exactly the names in `abi/libsonar.exports`.

## The host tools

With `SONAR_BUILD_TOOLS`, the package's `Tools` component has the host tools a port's build and its players run:

```cmake
find_package(sonarlib REQUIRED COMPONENTS Tools)
sonar_add_schema(my_port saves.schema PREFIX my_saves INCLUDES my_saves.h)
target_link_libraries(my_importer PRIVATE sonar::import)
```

| Tool | What it does |
|---|---|
| `sonar::sl-schema` | Writes C converters between a console structure and the port's, from a schema. |
| `sonar::sl-seam-audit` | Checks a port's translation units against its seam policy. |
| `sonar::sl-disc` | Shows, verifies and extracts GameCube disc images. |
| `sonar::sl-card` | Moves saves between a port's save store and Dolphin's memory card files. |
| `sonar::sl-package` | Lists, verifies and extracts the packages a port's importer writes. |

Each tool answers `--help` and `--version`. The version covers the tools' command lines and the CMake functions'
arguments as it covers the headers.

The component also brings two CMake functions:

- `sonar_add_schema(target schema PREFIX prefix [LANGUAGE C|CXX] [INCLUDES headers...])` runs `sl-schema` whenever the
  schema changes, and adds the converters it writes to the target. When the schema's pointers name their targets,
  the generated header includes `sonar/import_walk.h`, so the target links `sonar::import` for it; the generated code
  calls none of its functions.
- `sonar_add_schema_check(test schema TARGET target [PORT_CONVERTS ...])` adds a test that checks the schema's
  structures against the C types in the target's debug information, with gdb's Python. Without gdb it adds no test,
  and says so at configure.

[File formats](file-formats.md) describes the schema files, and [Porting a game](porting.md) where they fit in a port.

The tools run on the build machine, so a cross build takes them from a host install of the same version:
`SONARLIB_HOST_TOOLS_DIR` names that install's `lib/cmake/sonarlib`. No cross build has used it yet.

### Functions for a build with sonarlib as a subdirectory

A port that builds sonarlib as a subdirectory also has these, which the package does not install:

- `sonar_port_read(PREFIX prefix PORT root [REWRITE pass...])` reads a port laid out as [Porting a game](porting.md)
  describes: it runs `sl_port.py configure`, writes the port's overlays and reads the decompilation's units. It needs
  Python 3.11. With `REWRITE`, a build step runs the port's rewrite passes, `host64`, `layout` and `convert`, before any
  unit compiles, which needs libclang's Python bindings.
- `sonar_decomp_read_units(PREFIX prefix OBJDIFF objdiff.json)` reads a decompilation's units, their sources and the
  flags of the original build that change what the code means, from the `objdiff.json` of a decomp-toolkit project.
- `sonar_decomp_add_units(target PREFIX prefix ROOT root [UNITS ...] [DROP_DEFINES ...])` adds those units' sources to
  a target, each with its own flags and C units as `gnu17`, and an overlay in place of a unit's source where the port
  has one.
- `sonar_port_declarations(NAME test TARGETS target... REVIEWED file [JOBS n])` adds a test that the targets'
  units agree on each name's declarations but those a reviewed list names, by GCC 15's LTO link of their
  bytecode, and skips it by another compiler ([Declarations that disagree](porting.md#declarations-that-disagree)).
- `sonar_port_tree_lock(test...)` gives tests that change the build's tree while ctest runs, building a target in it
  or running `sl_port.py` on its `sl_port` folder, one lock, so `ctest -j` runs them one at a time and the rest beside
  them. The declarations and puns tests take it.
- `sonar_add_shaders(target SOURCES ... [RAY_SOURCES ...])` compiles a port's own HLSL shaders as the library's are
  compiled, and with `SONAR_SDL3_RAYS` its GLSL ray query shaders to SPIR-V for Vulkan.
- `sonar_profile_training(name [PREPARE ...] COMMAND ...)` adds a training run to a profile-guided build, and
  `sonar_profile_train_with(tests...)` puts tests already added into the training.

## Profile-guided builds

A profile-guided build compiles every target that links `sonar::base`, the library's and the port's alike, from counts
of the build's own runs:

1. Configure with `SONAR_PROFILE=GENERATE` and build. The programs then count their branches and calls into
   `SONAR_PROFILE_DIR` (`profile` in the build directory) as they run.
2. Run the training: `ctest -L profile_training`. It runs a port's preparations, removes the counts they wrote, then
   runs the library's budget runs and the runs the port adds with `sonar_profile_training`.
3. Configure the same build directory again with `SONAR_PROFILE=USE` and build.

A port adds the runs its players make, such as play at a display's rate, since counts of its tests alone would leave
the code play runs undertrained. The training runs with SDL's offscreen video and dummy audio, so nothing opens on the
desktop or plays. An installed library carries none of the profile's flags.

## The documentation

Where Doxygen 1.10 or newer is installed, the `docs` target writes these guides and the API reference, read from the
public headers, as HTML:

```sh
cmake --build --preset dev --target docs    # build/dev/docs/html/index.html
```

It is not part of the default build. Every warning Doxygen gives fails it, and the `api_docs` test runs it: a public
name without its comment, a broken reference in a comment, or a link to a page that does not exist. Graphviz's `dot`
draws the reference's diagrams where it is installed.
