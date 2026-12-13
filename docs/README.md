# sonarlib documentation

> **Early development.** sonarlib is at 0.x and under heavy work. Its API and ABI are not stable and change whenever
> the work needs them to.

These guides explain how to use sonarlib, a native runtime library for PC ports of decompiled games (GameCube first,
Switch 1 and Switch 2 next). The repository's `README.md` says what it is and how to try it. The API
reference, which Doxygen writes from the public headers, gives each function's full contract.

## Start here

- [Getting started](getting-started.md): build and install the library, add it to a program's build and run a first
  program on it.
- [Why sonarlib](why-sonarlib.md): what the library does for a port, and what it does not.
- [Porting a game](porting.md): how a port is laid out, where its seams go, the Dolphin SDK kit, the 64-bit and
  floating-point rules, assets and the seam audit.

## Guides

| Guide | What it covers |
|---|---|
| [Ticks, frames and interpolation](time-and-frames.md) | The tick and retrace clocks, the loop modes, presentation and pacing, and interpolation at any frame rate. |
| [Rendering](rendering.md) | The render module, the frame a tick records, meshes, textures, materials and models, classic materials and copies. |
| [Video settings](video-settings.md) | Binding a window to the `sonar.video.*` settings: each setting, when it applies, what it costs, and the preset. |
| [Audio](audio.md) | Voices and their sources, buses and aux effects, sinks and devices, the ADPCM decoders and how the kits use audio. |
| [Networking](networking.md) | TCP and UDP sockets, readiness call backs, name lookups and the `sonar.net.hosts` setting, for a kit that stands in for a console's network stack. |
| [Kits and formats](kits-and-formats.md) | The SDK and middleware kits a port calls from its seams, the rules kits keep, and the console data formats. |
| [Writing a kit](writing-a-kit.md) | How to author, register, audit, and plug in built-in or third-party middleware kits with `sonar_add_kit` and `<sonar/kit.h>`. |
| [Windows and input](windows-and-input.md) | The window system, displays, the main loop, pads and bindings, rumble, and input recording and replay. |
| [Settings and the overlay](settings-and-overlay.md) | Registering and reading settings, the settings file, the command line, and the overlay's pages, theme and fonts. |
| [Logging and crash reports](logging.md) | Log levels and modules, sinks, the log file and crash reports with a port's own lines. |
| [Files and saves](files-and-saves.md) | The file system's roots, packages, and saves with memory card import and export. |
| [Threads, time and memory](threads-and-memory.md) | Threads, the console CPU model, host time and allocation. |
| [File formats](file-formats.md) | The files the library and its tools read and write. |
| [Testing a port](testing.md) | Headless runs, replays, state hashes, golden images and the development API. |
| [Building and packaging](building.md) | What the build needs, its options, the CMake package, the shared library and its ABI check, and the host tools. |

## For contributors

[Architecture](architecture.md) describes how the library is built inside: its modules, threads and data flow.
[sonarlib's own tests](testing.md#sonarlibs-own-tests) lists its test presets and which ones a change must pass.

## The API reference

The public headers are C11. Every header is included as `sonar/...`; `sonar/sonar.h` starts and stops the library,
and each of the others covers one area, such as `sonar/window.h` or `sonar/render.h`. In the HTML reference, the
Files list has every header, and each name in these guides links to its reference.

Functions are named `sl_module_verb`, objects are handles, and creation takes a descriptor struct in which a zeroed
field means the default. Functions return `sl_result`; each function's comment names the errors it returns and the
threads that may call it.

The headers under `sonar/dev/` are a development API for tests and tools, outside the version promise;
[Testing a port](testing.md) describes them. Until 1.0, any release may change the API and the ABI, and the
repository's `CHANGELOG.md` lists each change. From 1.0 on, sonarlib follows
[semantic versioning](https://semver.org) for both.
