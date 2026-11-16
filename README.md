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

Status: early development, built and tested on Linux so far. In place:

- the runtime with its clock, pacer and console CPU model; windows, input with recording and replay, settings, files and saves; state hashes and dumps;
- frame recording with interpolation of transforms, cameras, draw parameters, frame meshes and particles, prepared on workers and batched, and retained models with skinning on the GPU;
- the GPU layer on SDL_GPU with its shader toolchain, and render sinks that check frames or draw them: render scale, widescreen, the 2D anchored and scaled apart from the 3D view, multisampling, supersampling, dynamic resolution, FSR 1, SMAA and motion vectors, each with its off switch;
- the GX display-list, texture and material decoders, a mesh builder that welds decoded vertices, a reader for Dolphin's FIFO logs, a GameCube disc reader with a tool that verifies and extracts the player's image, and GameCube memory card images and GCI files;
- kits for the Dolphin SDK's OS, video and pad libraries, Animal Crossing's emu64, JSystem's J2D, fonts and display, JAudio's DSP microcode and banks, and the memory card, a virtual one that keeps each file in the save store.

Animal Crossing, the first port, plays on it, in its own repository, with goldens against Dolphin, input replays and state hashes. On a device that takes SPIR-V each classic material draws with a vertex and a fragment shader written for it (M6 step 16c). Elsewhere one general shader still runs GX's TEV and lighting for every pixel and vertex, until M6's steps 16v and 16w bring the native shaders to Metal and Direct3D 12 and 16x deletes it ([docs/roadmap.md](docs/roadmap.md), Active work).

## Goals

sonarlib is a modern runtime that decompiled games run on natively. It is not a layer that translates the console's interfaces. The goals below hold for every system it gives a game, not only rendering: windows and displays, audio, input, files and saves, threads, time, the settings UI and mods.

1. **Native systems, not the console replayed.** Each system is designed as a modern one. The game keeps the behavior it can observe: what it computes, what it reads back, and when its waits and callbacks complete. How the library produces that behavior is the library's choice. Where the game cannot tell the difference, nothing rebuilds the console's step-by-step machinery: no GX state machine run per draw, no FIFO stream parsed, no vsync loop owned by the game. File reads come from mounted packages. Where a port keeps the game's card code, the card under it is a view of the save store, not a card image. Where game code does rely on a console rule, such as single-core preemption ([decisions.md](docs/decisions.md) D13), the library keeps that rule once, for every game.
2. **Converted once, at the edge.** Console data and the middleware's work become the library's own objects once, not on every use:
   - assets are converted to native layout when the player's build imports the game (D16, D38);
   - middleware geometry is compiled into retained meshes, materials and models, and each tick records instances of them with stable identities (D9, D43);
   - saves live in a modern store, and the original card files are still imported and exported (D36, D45);
   - the SDK's OS, video and pad objects are bound to core once, for every GameCube game (D41, D44).

   Decoding at runtime is left to data the game builds itself, and that is cached by content.
3. **Performance by design.** Without the console's call order and per-draw state, the library decides how work runs. It batches, sorts and instances draws, compiles each material into shaders of its own rather than interpreting it on the GPU (D47), prepares frames on worker threads, keeps copies on the GPU, and moves the middleware's draw-only work to the GPU (D32). The game thread does what the console's CPU did, once a tick. Work that grows with display rate, resolution or effects belongs to the library. The aim is high frame rates at high resolutions now, and room for weaker hosts later.
4. **Enhancements from the model, each with an off switch.** The library sees objects, cameras, lights and passes, so it gives every port the same enhancements as library features, with default rules in core:
   - interpolation to any frame rate, with motion vectors;
   - render scale and dynamic resolution;
   - any window size and aspect, the view widened, the menus and HUD anchored and scaled apart from it;
   - upscaling and anti-aliasing;
   - later, distance and detail options (D40).

   A port only marks its seams. Every enhancement has a `sonar.*` setting whose off state is the console's picture, sound or timing, for the original's accuracy and for weaker hosts ([rendering.md](docs/rendering.md), Fidelity tiers).
5. **Generic first.** Behavior lives where every game can use it: core for every game, and a kit for every game on that middleware. A port never carries what another port could use. Animal Crossing proves the library first, and Twilight Princess and other GameCube games follow on the same kits. Wii games and Switch games, Xenoblade Chronicles 2 among them, share the core (D22, D23). Other SDL3 platforms, such as Android and the web, are not ruled out.
6. **The game code stays the decompilation's.** A port replaces middleware backends and an audited list of seam files (D14, D15). Kits are called only from the seam files that stand in for the SDK or middleware they replace. Game code never calls a kit, and keeps its own logic.
7. **Transitional compatibility is scaffolding, and it has an exit.** Some pieces exist only to boot a port early:
   - the GX front end, which draws the seam files that still call GX (D20);
   - 32-bit host builds (D35).

   The seam audit counts every use, and a port is finished only without them: 64-bit, and with a player's build that links no GX front end (*seam complete*, `transitional 0`). The front end then stays in the repository for tests and as an aid when a new system is brought up, never in a player's build. Removing it is what lets the native design make every decision above. A result measured through the front end, for interpolation, an enhancement or performance, does not prove the library. Its proof is taken again on the native path.
8. **Proved, step by step.** With enhancements off, output is shown to match the original ([validation.md](docs/validation.md)) through several checks:
   - Dolphin's FIFO logs and goldens;
   - the console's own middleware in a differential test;
   - determinism and replay hashes.

   Enhancements are proved by a few lean scene tests: the off switch gives the 1x picture, and the rest is checked by hashes and by eye. Every step is specified before it is built and gated before it is merged ([roadmap.md](docs/roadmap.md), How a step is built).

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
