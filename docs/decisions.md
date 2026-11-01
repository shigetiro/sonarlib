# Decisions

Each record is either **Accepted** by the maintainer or **Proposed** and waiting for confirmation. Accepted records come in two tables: the first gives each decision's consequence, the second its reasoning and the alternative not chosen. A decision changes only by editing its record. IDs are never reused.

## Accepted

| ID | Decision | Consequence |
|---|---|---|
| D1 | sonarlib is a native library, not an SDK compatibility layer. Games call its API through kits at a few seams. | Console APIs appear only in `formats/`, `kits/`, the transitional front end (D20), and tests |
| D2 | Cross-platform through SDL3 | Windows, Linux and macOS first; mobile possible later |
| D3 | SDL_GPU is the primary GPU backend. OpenGL is a separate full backend and never limits the design. | Capability flags report features a backend lacks |
| D4 | The runtime owns time: simulation on ticks, presentation at any rate, interpolation | [time-and-interpolation.md](time-and-interpolation.md) |
| D5 | Upscaling, post-processing and other enhancements are built in and off by default | Every feature declares a fidelity tier |
| D6 | GameCube first, then Wii (D22). Switch is part of the design from the start (D23). | No API is shaped like one console's SDK |
| D7 | Decompiled SDK code is a behavioral reference only. sonarlib contains no Nintendo code or data. | Implementations are written from behavior and cite their reference symbolically |
| D8 | Public API in C, with a header-only C++ wrapper | C game code, such as Animal Crossing's Zelda64 engine, calls it directly |
| D18 | License: GPL-3.0-or-later, for copyleft protection | See the license notes below |
| D20 | Ports may link the transitional GX front end for game seam files during conversion | Separate library (`gx-frontend`). The seam audit counts every use. *Seam complete* means zero uses. Kits decoding display lists the game builds itself use the stateless decoder in `formats/gx`, which does not count. ([porting-model.md](porting-model.md)) |
| D21 | Port order: Animal Crossing, then Twilight Princess. Other decompilations serve as test content (FIFO logs, kit design) until a port of them tests something new. | Animal Crossing is [roadmap.md](roadmap.md) M6: the smallest seam and the start of `kits/jsys`. Twilight Princess is M7: the rest of `kits/jsys`, and a direct comparison with Dusklight. |
| D22 | Wii is planned, after the GameCube ports. Its GPU pipeline is the GameCube's. | `formats/gx` and the GameCube kits stay Wii-ready. Wii adds input profiles, memory, and file APIs. |
| D23 | Switch is planned in the design and built once a target's platform and rendering code is matched | Two kit families: `sead` for games built on Nintendo's sead library, and `mldev` for Monolith's own `ml` and grlib layer in Xenoblade 2, which uses sead only partly |
| D24 | zkit gains a source-port contract variant. The rewrite-era rule that confines shims to test oracles and importers is replaced. | [porting-model.md](porting-model.md) states the variant's terms |
| D25 | Enhancement order: interpolation, render scale, widescreen, spatial upscaling (FSR 1, NIS), SMAA. Then temporal upscaling. Scene-aware shadows and reflections last. NIS waits for compute shaders in the gpu layer, so SMAA came before it. | [roadmap.md](roadmap.md) M4 and M8 |
| D26 | Exact-tier simulation is enforced and tested with generic tools, the same for every port. A port claims it when its tests pass. No game gets its own determinism harness. | [porting-model.md](porting-model.md), [validation.md](validation.md) |
| D28 | The license adds a GPLv3 section 7 permission for proprietary GPU-vendor upscaling and frame-generation libraries (DLSS, XeSS, FSR 4), loaded as plugins through sonarlib's upscaler interface | The permission is written before outside contributions are accepted, so every contribution is made under it. It is limited to that interface and that kind of library. Its wording gets a review by someone qualified in licensing. |
| D34 | A port does not have to reproduce the original game. It may change rules, add content and systems, and replace whole parts. Library rules bind only the ports that claim the feature needing them. | Parity tests cover only what a port keeps from the original. Edits include a Change kind ([porting-model.md](porting-model.md)). |
| D38 | Ports are distributed as source only. The player builds a port from their own copy of the game: disc verification, extraction of data linked into the executable, compilation, import and the shader bake all run on the player's machine. Nothing compiled from the game or derived from its data is distributed. | Public CI runs the library's unit and synthetic tests. Port tests run on private runners with the developer's own copy. ([porting-model.md](porting-model.md)) |
| D39 | sonarlib provides the settings UI: an optional overlay with pages for library settings, to which ports add pages for their own | The `ui` module ([architecture.md](architecture.md)); settings in [platform.md](platform.md) |

### License notes for D18

- **Ports.** A port that links sonarlib is distributed under GPLv3-compatible terms. Twilight Princess and Animal Crossing are CC0, which is compatible. Melee's repository has no license file, so a distributed Melee port's status is unclear whatever sonarlib's license is (R17).
- **Code that may be adapted, with its notices kept:**
  - MIT, BSD, zlib, Apache-2.0 and CC0 sources: aurora, RT64, libultraship, SDL, SPIRV-Cross;
  - GPL-2.0-or-later: Dolphin;
  - GPL-3.0: Zelda64Recomp, pso-rewritten.
- **Ideas only:**
  - sources with no license: Ship of Harkinian;
  - noncommercial sources: Sonic Adventure 2 Battle Recompiled.
- **Proprietary upscalers:** only as plugins under the D28 permission. Nothing proprietary is linked into the library itself.

## Accepted, with rationale

| ID | Decision | Why | Alternative not chosen |
|---|---|---|---|
| D9 | Retained frames with identity-tagged transforms. Game draw code runs once per tick, and the presenter blends. | Game draw code may have side effects. Replaying a recorded frame is cheap at any rate, and identity enables motion vectors. | Re-running the game's painter, and some game draw code, every presented frame, with matrices substituted by address (Dusklight). Re-running display lists with matrices replaced by address (Ship of Harkinian). |
| D10 | Classic materials: an immutable, TEV-equivalent combiner model with integer precision in the Exact tier | Content is authored for TEV. A weaker model cannot be exact. | A modern physically based material, with TEV approximated |
| D11 | HLSL as the single shader source, compiled offline. Specialized variants baked by the player's build (D38), with a combiner ubershader as fallback. | No runtime compiler is needed on `sdlgpu`, and there is no stutter | Generating shaders at runtime on every backend |
| D12 | Game-thread mode is the default loop model for source ports | Every nested wait loop in the game keeps working | Inverting each game's loop into callbacks |
| D13 | The console CPU model (one token, interrupt context) for GameCube and Wii game threads | Decompiled code relies on single-core preemption rules | Free-running threads with added locks |
| D14 | The seam is the middleware. Kits replace middleware backends; format modules decode console data. | Measured: most console API use sits in middleware ([reference-projects.md](reference-projects.md)) | Replacing every SDK call site |
| D15 | A port is a branch of the decompilation with a `port/` directory. Seam files are substituted per file. | Upstream fixes stay mergeable, and the matching build keeps working | A separate repository with the decompilation as a submodule |
| D16 | Importers convert assets to native layout, using schema-generated converters | Removes most in-place endian and pointer-width work from game code | Swapping bytes at every read site (Dusklight: about 950 swap-on-read fields) |
| D17 | Rendering is validated against Dolphin through the FIFO-log oracle. Game data is never committed. | Validates TEV semantics before any port exists | Validating only through finished ports |
| D19 | sonarlib is not built on aurora. Format-level code from aurora may be adapted with attribution. | aurora's runtime model is the SDK API over Dawn, the opposite of D1 and D3 | Extending aurora with time, audio and post-processing |
| D27 | Exact-tier game code compiles with floating-point contraction off. Fused operations are written explicitly where the original fused. Console-specific operations go through a tested helper library. | The same result on every host and compiler, matching the original | Letting each compiler decide what to fuse |
| D29 | A deterministic mode runs every time source the game can observe on virtual time derived from the tick counter: the time base and calendar, alarms, audio-frame interrupts, retraces and retrace callbacks, read and card completions, and query results | Replays, online play and determinism tests need identical state from identical inputs. Real-time interrupts make it depend on host timing. | Determinism only at the tick level, with interrupts on real time |
| D30 | Frames carry what scene features need: the camera per view, world transforms rather than camera-multiplied ones, lights as objects with identity, the copy graph, and a class with flags per draw. Classes come from the hardware model, kits, analysis and rule files, never from per-game code. | Extra views, real shadows and reflections, and enhancements without hand tagging ([capabilities.md](capabilities.md)) | Tags placed by hand in each port, as in pso-rewritten |
| D31 | State dumps for divergence diagnosis. At a chosen tick, the game's global data and arena are written to a file, found through the build's symbol table. A tool compares two dumps by symbol, comparing pointers by what they point to. Restoring a dump is not a goal, and ports keep their own state wherever they like. | A mismatch in the hash matrix, or after a floating-point rule change, names the first variable that differs. Nothing is required of ports. | A snapshot boundary with restore: fibers, save and restore for every library object, and a rule that every port keeps game-visible state in the arena. Its uses are player features (rewind, run-ahead, rollback), its costs are permanent and fall on every port, and a port can still add it for itself later. |
| D32 | Performance model: the game thread does what the console's CPU did, once per tick: simulation and frame recording. Work that scales with display rate, resolution or effects is library code on the GPU or worker threads. Kits move draw-only middleware work (envelope skinning, particle expansion) to the GPU and mark order-independent draws for batching. | Presentation cost stays flat as display rates and resolutions rise, for every game, with no game code tuned per port | Running game draw code per presented frame, or optimizing each port's game code |
| D33 | GameCube and Wii game threads are host threads under the CPU token | Debuggers, profilers, sanitizers and third-party libraries work unchanged in port code, and no context switch is written per platform. The thread interface hides the backend, so a port can add fibers later. | Fibers with stacks in the arena. Their only benefit that matters is restorable stacks for snapshots, which D31 does not pursue. They hide game threads from debuggers, and host locks and thread-local storage misbehave across switches. |
| D35 | Ports target 64-bit little-endian hosts. 32-bit x86 builds are a transitional step, and big-endian hosts are not supported. sonarlib supplies fixed-width console typedefs, per-unit compiler semantics taken from the decompilation's build, converters for data that crosses a boundary, and audits for what remains. | macOS, ARM64 hosts and Switch code are 64-bit only. Large texture packs and render scales need the address space. The typedef and compiler-flag problems are the same in every game. | Keeping data big-endian in memory and swapping at every read. A big-endian host build, which no desktop GPU platform needs. |
| D36 | Saves live in a modern store: one file per save, with sections, metadata, atomic writes, backups and migrations. `formats/card` reads and writes the original formats, and `kits/card` is a virtual memory card for ports that keep the game's card code. | Players get safe saves, cloud sync and mod data. Saves still move to and from Dolphin and consoles, and a port with large card code, such as Animal Crossing, does not have to rewrite it. | Original card files as the only storage (no room for additions or mod data). A port-specific format with no route back to the original. JSON for the game's own data with a migration per version (Ship of Harkinian, 2 Ship 2 Harkinian): editable, but every field change needs a migration and every export a converter. |
| D37 | Mods are a library feature. sonarlib provides the loader, manifests, services, events and function hooks; kits and ports add their own services and events. Three kinds: data, script and native. sonarlib takes no part in how mods are distributed. | Most of a mod system is the same in every game: about four fifths of Dusklight's names no game type. Every port gets mods without building them, and a mod that uses only sonarlib and kit services runs on every port. Events and services survive port updates, and function hooks cover what they do not. | Each port building its own mod system (Dusklight). Data mods only. Hooks compiled into the port, so every code mod is a fork of it (Ship of Harkinian). Patching fixed addresses (SADX Mod Loader, Gecko codes), which needs a fixed binary: an official PC release, a static recompilation or an emulator, never a port compiled from source. |
| D41 | The Dolphin SDK's OS objects (message queues, threads, alarms, mutexes, conditions, interrupt state and the time base) are bound to core `os` once, in `kits/dolphin_os`. A port's glue defines the SDK's OS functions on the kit, so game code and the middleware built on them, such as Animal Crossing's libultra and JSystem's `JKRThread`, stay as the decompilation has them. Each object stays the game's struct at the game's address, bound to a core handle by its address, and keeps the fields game code reads. The exception covers the OS objects only: GX, VI, PAD, DVD and CARD stay middleware seams (D14). | The OS objects' behavior is the SDK's, the same in every game, and reaches core `os` the same way from either side: under the CPU token, its priorities and interrupt context (D13, D33). One binding serves every GameCube port and every wrapper built on the SDK, and the direct OS calls game code makes need no edits. | A kit per wrapper (`kits/ultra` for libultra's threads and queues, `kits/jsys` for `JKRThread`): each repeats the same queue and thread binding, and the direct calls outside the wrappers still need edits. |

## Proposed

| ID | Decision | Why | Alternative not chosen |
|---|---|---|---|
| D40 | Distance and detail options (draw distance, level of detail, effect distance) work through hooks where the game or middleware decides. A culling or detail hook returns two results: the game's, computed with the original camera and distances, which game code keeps reading; and the drawing result, computed with the options. In draw-only mode simulation is unchanged, provided game draw code run only for drawing writes no state that simulation reads. Draw-and-update mode lets game code read the widened result; it is Liberty and recorded with replays. | In Animal Crossing one cull flag, computed while drawing, also freezes and deletes actors, so widening it for widescreen or draw distance would change simulation. Two results keep both options compatible with Exact simulation, and make the gameplay change a separate, declared choice. | Widening the game's own checks: simple, but every distance or aspect option then changes what updates, so parity and shared replays break whenever it is on. |

## Open questions

| ID | Question | Recommendation | Changes |
|---|---|---|---|
| Q16 | Which package format and script language do mods use? | Settle at [roadmap.md](roadmap.md) M8. The language must run sandboxed without a JIT, so script mods work on iOS. Luau meets both and Dusklight uses it; WebAssembly is the alternative. | platform, architecture |

## Known risks

Each risk names how the plan covers it.

| ID | Risk | Cover |
|---|---|---|
| R1 | "SDK use confined to one or two files" is not reachable for most GameCube games. Twilight Princess makes about 3,100 GX calls from game code outside JSystem, about 2,770 of them outside debug blocks. | D14 and D20: the seam is the middleware plus an audited list of game files |
| R2 | GameCube knowledge cannot be avoided: assets carry GX display lists, register state and tiled textures | Confined to `formats/gx` (D1) |
| R3 | 64-bit and endianness work is larger than graphics work for most ports | D16, D35, the schema tool, per-unit compiler semantics, the seam audit's portability report, transitional 32-bit builds |
| R4 | GPU readbacks affect gameplay (`GXPeekZ` in Twilight Princess) | Depth and occlusion queries with a fixed delay in ticks, the same on every host; synchronous reads at 1x for validation |
| R5 | Floating-point results differ from the original | D27, the replay hash matrix, Dolphin traces |
| R6 | Inline assembly without a C fallback: about 80 blocks in Twilight Princess, about 4,400 lines in Animal Crossing's NES emulator | C equivalents through `legacy_math` and the floating-point helpers; unsupported features declared |
| R7 | Interpolation fails where identity is missing or reused | Three identity sources, forget on destroy, snaps with causes, overlay heat map |
| R8 | Middleware versions differ between games | Kits split into shared format-level code and per-game glue |
| R9 | Switch shaders exist only as compiled binaries. Translation tools carry legal and license risk. | D23; offline translation in a separate tool under `tools/`, run on the player's machine (D38), never in the runtime library |
| R10 | FIFO logs and captures contain copyrighted game data | Corpus tier: local and private only. Public CI uses synthetic scenes. |
| R11 | Shader and pipeline permutations cause stutter | D11 and the pipeline cache; budgets check for blocking compiles |
| R12 | SDL_GPU is young and missing features | Workarounds in [rendering.md](rendering.md); upstream fixes where possible |
| R13 | Port branches drift from upstream decompilations | Per-file substitution, minimal edits, edits tagged by kind |
| R14 | The scope is large for a small team | Risk-first milestone order; the oracle in M3 before any port |
| R15 | aurora-based ports (Dusklight, melee-pc) already exist. Dusklight already ships high-frame-rate interpolation and enhancements on six platforms. | sonarlib's difference must show in results: the same features for every game without per-game rendering code, validated against Dolphin. Animal Crossing (M6) tests the library part. Twilight Princess (M7) is measured against Dusklight on the same game. Kit reuse is tested only when a second JSystem game is ported. |
| R16 | Interpolation adds up to one tick of latency: 17 ms in a 60 Hz game, 33 ms at 30 Hz | Each port chooses its default mode; Off presents without delay |
| R17 | Some decompilations have no license (Melee) | Ask the project before distributing binaries. Tests and local builds are unaffected. Neither planned port is affected. |
| R18 | Decompiled code may rely on behavior the hardware tolerated: uninitialized reads, reads past an array into neighboring data that widening has moved | Sanitizer builds run the replay corpus; determinism tests report the first divergence |
| R19 | Extra views of a recorded frame show holes where the game culled objects outside its own camera | Culling hooks in kits and ports that return the game's result and the drawing result separately (D40); extra views limited to angles the hooks cover |
| R20 | Native mods built against one port build break on the next | Events and services are the stable interface. The loader checks the build a native mod was compiled against. |
