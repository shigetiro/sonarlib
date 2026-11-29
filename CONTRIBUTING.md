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
| `corpus` | FIFO logs from games you own | `corpus` |
| `dolphin` | A build tree of Dolphin, named by `SONAR_DOLPHIN_BUILD` | `dolphin` |

`check-tests` fails unless every registered test of an enabled tier ran and passed, so a test that silently did not
run is caught. The `asan` and `tsan` presets build with sanitizers. Tests never open a window on the desktop.

Before sending a change, make sure that:

- the `dev` preset builds without warnings, `ctest` passes and `check-tests` passes;
- a change to rendering or the GPU layer passes the `gpu` preset;
- a change to threading passes the `tsan` preset;
- a change to the public headers, the exports or the install passes the `shared` preset.

## Code style

- C11 for the public headers and C sources, C++20 inside the library.
- Format with the repository's `.clang-format`, by clang-format 23: 4-space indents, 120 columns. The `repo_format`
  test fails on a file clang-format would change (`clang-format -i FILE` fixes it); with no clang-format 23 found, the
  test is not added. `.editorconfig` covers the other files.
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
- **Exports.** Every public function and variable is declared with `SL_API` at the start of its line. A `sonar/dev/`
  header's functions take `SL_DEV_API` instead, and an internal header's take neither. The shared library, `libsonar`,
  exports the `SL_API` names and nothing else. The Dolphin SDK kit's `sl_dolphin_sdk_*` functions take no marker
  either, since that kit is a static library in every build. [`abi/libsonar.exports`](abi/libsonar.exports) records
  the exported names, and the `abi_exports` test (`shared` preset) fails when `libsonar`, the headers and the list
  disagree: a new function goes on the list in the same change, and taking a name off it breaks the ABI.
- **Binary interface.** [`abi/`](abi/) records `libsonar`'s binary interface on each platform that has a record, now
  only Linux on x86-64 (`libsonar-linux-x86_64.abi`): its functions and the types they reach, as far as the public
  headers define them. The `abi_check` test (`shared` preset) compares each build with debug information against it,
  using libabigail's `abidw` and `abidiff`, with GCC or Clang. While the library keeps the record's `SONAME`, only
  additions pass: new functions, new values at the end of an enum, and fields appended to a struct that may grow. Any
  other change fails until it is undone or the version is raised, before 1.0 the minor and from 1.0 the major, with
  the changelog saying so; the test then lists the changes and passes. Each release records its interface with
  `cmake --build build/shared --target abi_baseline`.
- **Handles.** An object that frames can refer to is a handle, `typedef struct { uint32_t id; } sl_mesh;`. A zero handle
  is invalid, and a stale one is detected in debug builds. A working object the caller owns, which no frame refers to,
  is a pointer to an opaque struct.
- **Descriptors.** Creation takes a descriptor struct, filled with designated initializers. A zeroed field means the
  documented default.
- **Lifetimes.** An object is made by `_create` and freed by `_destroy`, or by `_release` where frames may still refer
  to it (meshes, materials, textures, models), which frees it once none can; a file, disc or card image read through an
  object opens with `_open` and frees with `_close`, and a loaded save and a polled read are freed by `sl_save_release`
  and `sl_fs_read_release`. A kit that stands in for one of the console's libraries, of which a process has one, starts
  with `sl_<kit>_init(desc)` and stops with `sl_<kit>_shutdown()`. A NULL desc takes every default, unless a field has
  none (the card kit's game codes, the JAudio DSP's ARAM); a second init returns `SL_ERROR_ALREADY_INITIALIZED` until
  shutdown, except `sl_pad_init`, which repeats as PADInit did; and a shutdown while stopped does nothing.
- **Sized structs.** A struct that may gain fields starts with `uint32_t struct_size SL_SIZE_INIT(T)`. A C caller sets
  it with `SL_SIZE(T)` in its initializer, `sl_window_desc desc = {SL_SIZE(sl_window_desc), .width = 640};`, and in
  C++ it starts at the struct's size. Fields are only ever added at the end, and only where they grow the struct on
  32-bit and 64-bit builds alike, so that each size names one version. The library reads a struct from an older
  caller over zeros, so the new fields take their defaults, and writes only as much of an output struct as the
  caller's size holds. It refuses a struct_size it does not know with `SL_ERROR_INVALID_ARGUMENT` and a log that names
  the type. A growable struct embedded in another is a pointer.
- **Frozen structs.** A struct without `struct_size` keeps its layout until the next major version: handles, vectors,
  array elements, mirrors of the console's registers and file formats, and small results. One exception: a struct the
  library owns and gives out by const pointer, such as `sl_log_record` and `sl_disc_info`, may gain fields at its end,
  so a caller reads it where it is and does not copy it by value. The comment just before it says that it "may gain
  fields at its end", in those words, which the ABI check reads.
- **Enums** are int-sized: `sonar/result.h` stops a build that packs them smaller, as `-fshort-enums` does. An enum
  that may gain values has no count or maximum value, and a caller that walks its values asks the library where they
  end, as with `sl_disc_get_system`. A count stays only where the console fixes it, such as the DSP's nine buses
  (`SL_VOICE_SEND_COUNT`) or GX's vertex attributes, and then it may size arrays in the API.
- **Errors.** A function that can fail returns `sl_result`, or its module's own result enum where callers act on finer
  causes (`sl_disc_result`, `sl_card_result`, `sl_memcard_result`, `sl_gx_dl_result`): 0 is success, and the module has
  a `_result_string` for it. A function that makes an object returns it, a zero handle or NULL on failure, or returns a
  result and passes the object out. A function's comment names the errors it returns, besides the sized-struct
  refusal. Nothing throws across the API. A programming error asserts in debug builds and logs in release builds.
- **Threads.** Each function's comment says which threads may call it: any thread, the game thread or the main thread.
- **Documentation.** Every public name has a Doxygen comment, in plain prose whose first sentence sums it up:
  `/** ... */` just before it, or `/**< ... */` after it on its line. A function's comment says what it does, what
  its arguments mean where their names do not say it (NULL, units, ranges, who owns what), what it returns, each
  error it returns and when, and last which threads may call it. Each field, enum value and macro has its own. A
  family of functions with one contract, such as a load for each width, shares one comment in a Doxygen member group:
  `/** @name ... */`, then `/** @{ */` before the family and `/** @} */` after it. A header starts with a
  `/** @file` comment that says what the module is for. `cmake --build <build> --target docs` writes the guides and
  the reference to `<build>/docs/html`, and the `api_docs` test fails on any warning Doxygen gives, such as a public
  name without its comment.
- **Memory.** The library allocates through the allocator given to `sl_init`, and never once per presented frame. The
  overlay is the one exception while it is shown, because RmlUi allocates as it lays out text.
- **Booleans** in structs are `int32_t`. In a callback, the user pointer is the first argument.
- **Capabilities.** A GPU backend declares the renderer features it was written to carry in
  `gpu::Caps::render_features`, and a new backend declares none until each is proven on it. A setting that needs a
  feature the running system lacks is marked with `sl_settings_set_available`, never silently ignored, and its
  value is kept.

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
