# sonarlib

sonarlib is a native runtime library for PC ports of decompiled console games: GameCube first, then Wii, with Nintendo Switch built into the design. A port compiles the decompilation's game code natively. It replaces the console SDK at a small number of seams, and through them the game uses sonarlib for:

- graphics
- windows and displays
- audio
- input
- files and saves
- threads
- time

In exchange, every port gets features the original hardware never had:

- simulation decoupled from rendering, with interpolation to any frame rate;
- render resolution independent of output resolution, including dynamic resolution;
- built-in upscaling, anti-aliasing and post-processing;
- widescreen with anchored HUDs;
- deterministic replays and headless runs;
- 64-bit little-endian builds, with the type, compiler-flag and byte-order work that is the same in every game done once;
- saves in a modern store that still import and export original card files;
- one mod system for every port: data, script and native mods, with services, events and function hooks;
- a validation harness against the original game running in Dolphin.

The library owns the clock, threads, memory and the frame, so it also sees what each frame contains: objects, cameras, lights and passes. [docs/capabilities.md](docs/capabilities.md) covers what that enables beyond porting: performance that scales on the GPU and across cores, shadows and reflections without hand tagging, and tools for decompilation projects.

Status: early development, built and tested on Linux so far. In place: the runtime with its clock, pacer and console CPU model; windows, input, settings, files and saves; frame recording with interpolation of transforms, cameras, draw parameters, frame meshes and particles, prepared on workers and batched; the GPU layer on SDL_GPU with its shader toolchain; render sinks that check frames or draw them, with render scale, widescreen anchors, FSR 1, SMAA and motion vectors; and the GX display-list, texture and material decoders, a mesh builder that welds decoded vertices, a reader for Dolphin's FIFO logs, a GameCube disc reader with a tool that verifies and extracts the player's image, GameCube memory card images and GCI files, a virtual memory card that keeps each file in the save store, and a host renderer for Animal Crossing's DSP microcode. [docs/roadmap.md](docs/roadmap.md) has the milestones.

## How sonarlib differs from a compatibility layer

[aurora](https://github.com/encounter/aurora) is a source-level GameCube SDK compatibility layer. The game keeps calling `GXSetTevOp`, `PADRead` and `DVDOpen`. aurora reimplements those calls by decoding an emulated GPU command stream and running a GX state machine per draw. That approach is the fastest way to get a decompilation running, and several ports ship on it.

sonarlib answers a different question. It asks what a modern runtime for decompiled games should look like, and how game code should talk to it.

| | SDK compatibility layer (aurora) | sonarlib |
|---|---|---|
| What the game calls | The console SDK: GX, VI, PAD, DVD, CARD, OS | The sonarlib API, reached through middleware kits at a few seams per game |
| GPU work model | Global GX state changed per draw and decoded from an emulated FIFO | Retained frames: immutable meshes and materials, plus transforms tagged with stable identities |
| Console data formats | Decoded at runtime on each use | Converted when the player's build imports the game; runtime decoding only for data the game builds itself, cached |
| Time | The game's own vsync loop | The runtime owns the simulation clock and presentation: fixed or variable tick, any display rate, interpolation |
| Resolution and post-processing | Internal resolution scale | Render resolution separate from output, supersampling, dynamic resolution, upscalers, a post-processing chain, HUD anchoring |
| Audio, threads, OS semantics | Not provided | A voice engine with console-equivalent effects, and a console CPU model for threads and interrupts |
| Platforms | GameCube and Wii SDKs | GameCube, then Wii on the same GPU path, then Switch; the API is not shaped like any one console's SDK |
| Validation | Not provided | Dolphin FIFO-log oracle, golden frames, frame-rate sweeps |
| Mods | Built by each port (Dusklight's mod system is about 23,000 lines) | Library feature: loader, services, events and function hooks. Ports add game services. |

Ports built on aurora add these features one game at a time. Dusklight, the Twilight Princess port, adds simulation decoupled from presentation, interpolation, render scale, bloom and texture replacement. That takes about 75,000 lines of its own code, edits in about 1,660 decompilation files, and interpolation handlers per subsystem ([reference-projects.md](docs/reference-projects.md)). sonarlib's bet is that most of that work belongs in a library, shared by every game that uses the same middleware.

GameCube knowledge does not disappear. It has a fixed home:

- **`formats/`** holds the GX texture, display-list and material decoders, THP video, disc images and original save files.
- **`kits/`** holds the middleware adapters.
- **`gx-frontend`** is the transitional GX front end, which ports may link while they convert seam files.

Core sonarlib never includes any of them. The materials model can express everything the GameCube's TEV pipeline can, because the content was authored for TEV. That expressiveness lives in an immutable material object created at load time, not in a per-draw global state machine.

## Principles

1. **Native API, console formats at the edges.** Console encodings appear only in `formats/`, `kits/`, the transitional GX front end, the ADPCM decoders in `base`, and the test oracle.
2. **The seam is the middleware.** Ports replace the backends of the middleware layer (JSystem, HSD, emu64, MusyX, sead, `ml::Dev*`) and a short, audited list of game files. They do not replace every SDK call site. The seam audit measures this.
3. **The runtime owns time.** Simulation runs on ticks. Presentation samples the two latest ticks. Simulation results never depend on the display rate.
4. **Exact when asked.** With enhancements off and render scale at 1x, sonarlib reproduces the original's output within the tolerances in [docs/validation.md](docs/validation.md). Every library enhancement is opt-in. How far a port departs from the original game is the port's choice.
5. **No console code in the library, no game in the port.** Decompiled SDK code is a behavioral reference only; sonarlib contains no Nintendo code or data. Ports ship as source, and each player builds one from their own copy of the game ([decisions.md](docs/decisions.md) D38).
6. **OpenGL never limits the design.** SDL_GPU (Vulkan, D3D12, Metal) is the primary backend. OpenGL is a full backend for reach. A feature that needs SDL_GPU says so in its capability flags.
7. **Defaults, not a mold.** A port does not have to be a copy of the original game. It may change rules, add content and add systems. Every library service is a default that a port can extend or bypass: programmable materials for its own content and passes, state-sampled presentation for its own renderer, worker threads off the CPU token, its own settings. A feature that needs rules from port code binds only the ports that claim it, the way a port claims the Exact tier by passing its tests.

## Documents

| Document | Contents |
|---|---|
| [architecture.md](docs/architecture.md) | Layers, modules, dependency rules, API conventions, threads, build |
| [porting-model.md](docs/porting-model.md) | How a decompilation becomes a port: seams, kits, 64-bit and endianness, seam audit |
| [rendering.md](docs/rendering.md) | GPU backends, shaders, frames, materials, copies and readbacks, resolution, post-processing |
| [time-and-interpolation.md](docs/time-and-interpolation.md) | Clock, ticks, presentation, pacing, input timing, interpolation |
| [audio.md](docs/audio.md) | Device, voice engine, codecs, effects, audio frame callback, kits |
| [platform.md](docs/platform.md) | Windows, input devices, files and saves, console CPU model, memory, settings |
| [validation.md](docs/validation.md) | Oracles, goldens, frame-rate sweep, determinism, budgets, seam audit |
| [capabilities.md](docs/capabilities.md) | What the library's layer enables beyond porting: performance, rendering, time, audio, simulation, tools, limits |
| [roadmap.md](docs/roadmap.md) | Milestones and exit criteria, the work in progress, and M6's step table |
| [steps/](docs/steps/README.md) | Each step's spec, one file a step |
| [decisions.md](docs/decisions.md) | Decision records, open questions, known risks |
| [reference-projects.md](docs/reference-projects.md) | Measured seams of target decompilations, prior art with licenses, and mods and saves in other ports |

## License

sonarlib is licensed under the GNU General Public License, version 3 or any later version, with an added permission for vendor upscaler plugins ([decisions.md](docs/decisions.md) D28). A port that links it is distributed under GPLv3-compatible terms. [decisions.md](docs/decisions.md) D18 lists what this means for ports and for code adapted from other projects.
