# Writing a kit (in-tree and third-party)

A **kit** stands in for one console middleware library where it meets the hardware (for example `j3d`, `jsys`, `ninja`,
`emu64`, `jaudio`, or a custom game engine renderer/audio middleware). sonarlib ships built-in kits in `kits/`
(cross-platform kits such as `kits/ninja` and console-specific kits under `kits/<system>/`, e.g. `kits/gc/`), and
supports **third-party kits** written outside the sonarlib repository with the same CMake helper, GX-free audit, and
runtime lifecycle registry.

## Rules every kit follows

1. **Public API only.** A kit links `sonar::core` (and optional `sonar::fmt_*` format modules) and includes only public
   headers under `<sonar/...>`. It never includes `src/core/`, backend, or SDL headers.
2. **No GX, no TEV emulation.** A kit never calls or defines any `GX*` function or `sl_gxf_*` front-end symbol. Models,
   shapes, display lists, and textures compile once into core `sl_mesh`, `sl_material`, and `sl_texture` handles, and
   each tick records retained draws with stable 64-bit identities (`SL_ID`). `sonar_add_kit()` enforces this on ELF
   hosts via `check_no_gx.cmake`.
3. **C11 public headers.** Public headers use `SL_EXTERN_C_BEGIN` / `SL_EXTERN_C_END`, `SL_API` on exported `sl_`
   functions (omitted only for `DEFINES_FOREIGN_ABI` kits that export a middleware's own C symbols), and sized
   descriptors (`SL_SIZE_INIT` / `SL_SIZE`).
4. **Deterministic compilation.** Kits build as C11 / C++20 with `-ffp-contract=off`.

## Three ways to build and plug in a third-party kit

### 1. Standalone CMake project against an installed sonarlib

`find_package(sonarlib REQUIRED)` automatically provides `sonar_add_kit()` and `sonar_check_kit_no_gx()` (from
`SonarKit.cmake`):

```cmake
cmake_minimum_required(VERSION 3.25)
project(my_custom_kit LANGUAGES C CXX)

find_package(sonarlib REQUIRED)

sonar_add_kit(my_middleware
    NAMESPACE myorg
    SOURCES src/my_middleware.cpp
    INCLUDE_DIRS include
    LINKS sonar::fmt_gx
)
```

A port then links `myorg::kit_my_middleware` beside `sonar::sonar`.

### 2. Side-loading into sonarlib via `SONAR_EXTRA_KITS`

Pass one or more external kit directories (each with a `CMakeLists.txt` calling `sonar_add_kit(...)`) when configuring
sonarlib or any port that uses `add_subdirectory(sonarlib)`:

```sh
cmake -B build -DSONAR_EXTRA_KITS="/path/to/kit_foo;/path/to/kit_bar"
```

Side-loaded kits are built with sonarlib, automatically audited by `kits_no_gx`, bundled into `sonar::sonar` (both
static and `SONAR_BUILD_SHARED`), and installed alongside built-in kits.

### 3. Adding directly inside a port repository

A port using `add_subdirectory(sonarlib)` or `FetchContent_MakeAvailable(sonarlib)` already has `sonar_add_kit()`
available in scope:

```cmake
add_subdirectory(third_party/my_kit)
target_link_libraries(my_port PRIVATE myorg::kit_my_middleware sonar::sonar)
```

## Runtime registration (`<sonar/kit.h>`)

Any built-in or third-party kit can register with sonarlib's runtime via `<sonar/kit.h>` so the runtime checks ABI
compatibility (`SL_VERSION`), drives frame lifecycle hooks, queries stats, and tears down remaining kits safely before
`sl_shutdown()` stops the renderer and audio modules:

```c
#include <sonar/kit.h>

static void my_kit_frame_end(void* user, sl_frame* frame) {
    /* flush open batches or update per-frame caches */
}

static void my_kit_shutdown(void* user) {
    /* release core meshes, materials, and textures */
}

sl_result my_kit_init(my_kit_state* state) {
    sl_kit_desc desc = {SL_SIZE(sl_kit_desc)};
    desc.name = "myorg.my_middleware";
    desc.version = "0.1.0";
    desc.description = "Custom middleware renderer on sonarlib";
    desc.flags = SL_KIT_FLAG_RENDER | SL_KIT_FLAG_THIRD_PARTY;
    desc.user = state;
    desc.on_frame_end = my_kit_frame_end;
    desc.on_shutdown = my_kit_shutdown;
    return sl_kit_register(&desc);
}
```

## Reference implementation

See `kits/gc/j3d` in sonarlib for a complete kit built with `sonar_add_kit()` that compiles JSystem J3D shapes and
materials into `sonar::core` meshes, classic materials, and textures, and registers with `<sonar/kit.h>`.
