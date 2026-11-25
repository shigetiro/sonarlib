# Contributing to sonarlib

## Building and testing

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
cmake --build --preset dev --target check-tests
```

Every test belongs to a tier. A build only builds and runs the tiers in `SONAR_TEST_TIERS`:

| Tier | Needs | Preset |
|---|---|---|
| `unit` | Nothing | every preset |
| `synthetic` | Generated scenes and sounds, no game data; headless | every preset |
| `gpu` | A GPU the SDL_GPU backend can use | `gpu`, `asan-gpu` |
| `corpus` | FIFO logs and audio captures from games you own | `corpus` |
| `dolphin` | A build tree of Dolphin, named by `SONAR_DOLPHIN_BUILD` | `dolphin` |

`check-tests` fails unless every registered test of an enabled tier ran and passed, so a test that silently did not
run is caught. The `asan` and `tsan` presets build with sanitizers. Tests never open a window on the desktop.

Before sending a change, make sure that:

- the `dev` preset builds without warnings, `ctest` passes and `check-tests` passes;
- a change to rendering or the GPU layer passes the `gpu` preset;
- a change to threading passes the `tsan` preset.

## Code style

- C11 for the public headers and C sources, C++20 inside the library.
- Format with the repository's `.clang-format`: 4-space indents, 120 columns. `.editorconfig` covers the other files.
- Every source file starts with `SPDX-License-Identifier: GPL-3.0-or-later`.
- A comment says what the code does and why, in the present tense. Comments do not refer to plans, tickets, dates,
  people or how the code used to be: put that in the commit message.
- Name the console behavior you match and its source (Dolphin, the SDK's documented behavior, a hardware test) where
  it is not obvious.

## Public API conventions

The public API is C, in `include/sonar/` and each module's `include/sonar/` directory.

- **Where headers go.** Core's headers are `include/sonar/<area>.h` and base's are `src/base/include/sonar/<name>.h`.
  A format module's are under `sonar/fmt/<format>/`, and a kit's under `sonar/kit/<kit>/`, each in its own
  `include/` directory. A header outside the version promise, for a test, measurement or porting tool, goes in that
  directory's `sonar/dev/`; base's internal headers are in `sonar/base/`. Neither is installed. The include guard is
  `SONAR_` and the path below `sonar/`, in capitals with `_` for each separator: `sonar/kit/pad/pad.h` has
  `SONAR_KIT_PAD_PAD_H`.
- **Self-contained.** Every installed header compiles as C on its own, which the package test checks. The two
  exceptions are the legacy headers, which `sonar::legacy` puts first in a unit itself, and the Dolphin SDK kit's
  layout check, which a port includes after its own SDK headers.

- **Names.** Functions are `sl_<module>_<verb>`, or `sl_<object>_<verb>` for a module's objects (`sl_texture_create`,
  `sl_frame_draw`). Types are `sl_<name>`, constants and macros are `SL_<NAME>`. A getter that pairs with a setter is
  `sl_<x>_get_<y>`, and a predicate is `sl_<x>_is_<y>`.
- **Exports.** Every public function is declared with `SL_API`. Nothing else is exported.
- **Handles.** An object that frames can refer to is a handle, `typedef struct { uint32_t id; } sl_mesh;`. A zero handle
  is invalid, and a stale one is detected in debug builds. A working object the caller owns, which no frame refers to,
  is a pointer to an opaque struct.
- **Descriptors.** Creation takes a descriptor struct, filled with designated initializers. A zeroed field means the
  documented default.
- **Sized structs.** A struct that may gain fields starts with `uint32_t struct_size SL_SIZE_INIT(T)`. A C caller sets
  it with `SL_SIZE(T)` in its initializer, `sl_window_desc desc = {SL_SIZE(sl_window_desc), .width = 640};`, and in
  C++ it starts at the struct's size. Fields are only ever added at the end. The library reads a struct from an older caller over zeros, so the new fields take their
  defaults, and writes only as much of an output struct as the caller's size holds. It refuses a struct_size it does
  not know with `SL_ERROR_INVALID_ARGUMENT` and a log that names the type. A struct without the field is frozen, such
  as a handle, a vector or an array element, and says so; a growable struct embedded in another is a pointer.
- **Errors.** A function returns `sl_result` or a handle. Nothing throws across the API. A programming error asserts in
  debug builds and logs in release builds.
- **Threads.** Each function's comment says which threads may call it: any thread, the game thread or the main thread.
- **Memory.** The library allocates through the allocator given to `sl_init`, and never once per presented frame. The
  overlay is the one exception while it is shown, because RmlUi allocates as it lays out text.
- **Booleans** in structs are `int32_t`. In a callback, the user pointer is the first argument.

## Versions and deprecation

The version is the one in `project()` in the top `CMakeLists.txt`. The build writes it into `sonar/version.h`, the
package's version file and the library itself.

- **Before 1.0**, a change to the public API or ABI is allowed in any minor release. Patch releases keep both.
- **From 1.0**, a minor release may add to the API but changes nothing callers already use. Only a major release
  removes or changes something.
- **Deprecation.** A name that is replaced keeps working, marked `SL_DEPRECATED("use sl_new_name")`, for at least one
  minor release before it is removed. This starts with the first release.
- **Changelog.** Every change to the API, the ABI, a file format or a command-line tool goes under `[Unreleased]` in
  the [changelog](CHANGELOG.md), with what callers have to change.

## Third-party code

- Adapt outside code only from its official, current upstream, never from a copy vendored in another project.
- Its license must be compatible with GPLv3. Keep its license and copyright notices with it.
- Vendored code lives unmodified in `third_party/`. A downloaded dependency is pinned to a release and checked by
  SHA-256.

## Game data

Never commit game data, disc images, memory card files or code taken from a console SDK. Tests that need game data
belong to the `corpus` tier and read it from outside the repository.

## Commits

- One change per commit. Each commit builds and passes the tests.
- The subject is a single sentence in the imperative mood that says what the change does, with no prefix:
  "Add shadow textures to the material IR".
- New features, fixes and API changes get a line in the changelog's Unreleased section.

## License

sonarlib is licensed under GPL-3.0-or-later. By contributing you agree that your contribution is licensed under the
same terms.
