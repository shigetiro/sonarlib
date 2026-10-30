# Decisions

Each record is either **Accepted**, meaning it comes from the project's goals, or **Proposed**, meaning it waits for the maintainer's confirmation. A decision changes only by editing its record.

## Accepted

| ID | Decision | Consequence |
|---|---|---|
| D1 | sonarlib is a native library, not an SDK compatibility layer. Games call its API through kits at a few seams. | Console APIs appear only in `formats/`, `kits/`, the transitional front end, and tests |
| D2 | Cross-platform through SDL3 | Windows, Linux and macOS first; mobile possible later |
| D3 | SDL_GPU is the primary GPU backend. OpenGL is a separate full backend and never limits the design. | Capability flags report features a backend lacks |
| D4 | The runtime owns time: simulation on ticks, presentation at any rate, interpolation | [time-and-interpolation.md](time-and-interpolation.md) |
| D5 | Upscaling, post-processing and other enhancements are built in and off by default | Every feature declares a fidelity tier |
| D6 | GameCube first; Switch is part of the design from the start | No API is shaped like one console's SDK |
| D7 | Decompiled SDK code is a behavioral reference only. sonarlib contains no Nintendo code or data. | Implementations are written from behavior and cite their reference symbolically |

## Proposed

| ID | Decision | Why | Alternative not chosen |
|---|---|---|---|
| D8 | Public API in C, with a header-only C++ wrapper | Melee and the Zelda64-engine code in Animal Crossing are C. A C ABI is stable and binds anywhere. | C++-only API |
| D9 | Retained frames with identity-tagged transforms. Game draw code runs once per tick, and the presenter blends. | Game draw code may have side effects. Replaying a recorded frame is cheap, and identity enables motion vectors. | Re-running game draw traversal per presented frame (Dusklight). Re-running display lists with matrices replaced by address (Ship of Harkinian). |
| D10 | Classic materials: an immutable, TEV-equivalent combiner model with integer precision in the Exact tier | Content is authored for TEV. A weaker model cannot be exact. | A modern physically based material, with TEV approximated |
| D11 | HLSL as the single shader source, compiled offline. Specialized variants baked at import, a combiner ubershader as fallback. | No runtime compiler is needed on `sdlgpu`, and there is no stutter | Generating shaders at runtime on every backend |
| D12 | Game-thread mode is the default loop model for source ports | Every nested wait loop in the game keeps working | Inverting each game's loop into callbacks |
| D13 | The console CPU model (one token, interrupt context) for GameCube game threads | Decompiled code relies on single-core preemption rules | Free-running threads with added locks |
| D14 | The seam is the middleware. Kits replace middleware backends; format modules decode console data. | Measured: most console API use sits in middleware ([reference-projects.md](reference-projects.md)) | Replacing every SDK call site |
| D15 | A port is a branch of the decompilation with a `port/` directory. Seam files are substituted per file. | Upstream fixes stay mergeable, and the matching build keeps working | A separate repository with the decompilation as a submodule |
| D16 | Importers convert assets to native layout, using schema-generated converters | Removes most in-place endian and pointer-width work from game code | Swapping bytes at every read site |
| D17 | Rendering is validated against Dolphin through the FIFO-log oracle. Game data is never committed. | Validates TEV semantics before any port exists | Validating only through finished ports |
| D18 | License: MIT | Matches aurora, libultraship and RT64. Usable by ports under any license. | GPLv3 or MPL 2.0 |
| D19 | sonarlib is not built on aurora. Format-level MIT code from aurora may be adapted with attribution. | aurora's runtime model is the SDK API over Dawn, the opposite of D1 and D3 | Extending aurora with time, audio and post-processing |

## Open questions

These need a decision from the maintainer. Each one names the documents it changes.

| ID | Question | Recommendation | Changes |
|---|---|---|---|
| Q1 | May a port link the transitional GX front end for game seam files during conversion? | Yes, as a separate library, counted by the seam audit, with *seam complete* defined as zero uses | porting-model, roadmap M6 to M8 |
| Q2 | Is a C public API acceptable (D8)? | Yes | architecture |
| Q3 | Library license (D18)? Can code you wrote in pso-rewritten (GPLv3) be relicensed into sonarlib? | MIT. Relicense your own pso-rewritten pieces: the tick clock, input deadlines, pacer, telemetry, texture decoders, the presentation budget test. | architecture, reference-projects |
| Q4 | Order of first ports? | Melee, then Animal Crossing, then Twilight Princess | roadmap |
| Q5 | Switch: when, and how to handle compiled Maxwell shaders? | Design only until Xenoblade 2's platform and rendering code is matched. Then translate shaders offline (Ryujinx-derived, MIT) to SPIR-V, and keep a registry of rewritten shaders for the ones that matter. | roadmap M10, rendering |
| Q6 | Should zkit gain a source-port contract variant? | Yes: edits limited to the four declared kinds, transitional use tracked, matching build preserved | porting-model |
| Q7 | Is OpenGL 3.3 and GLES 3.0 the right floor, with `gl` as a full backend rather than a fallback? | Yes | rendering |
| Q8 | Which ports must claim Exact-tier, bit-for-bit simulation? | Melee (replays and competitive play), and any game where replays or speedruns depend on it | validation, porting-model |
| Q9 | Is the Wii in scope? Many decompilations target Wii versions, and its GPU is a GameCube GPU with more memory. | Out of scope for 1.0, but keep the formats and kits Wii-ready | roadmap |
| Q10 | Which enhancements matter first? | Render scale, widescreen, FSR 1 or NIS, SMAA, interpolation. Then temporal upscaling. Scene-aware shadows and reflections last. | roadmap M4 and M9 |
| Q11 | Does sonarlib provide the user-facing settings UI, or does each port? | sonarlib provides an optional overlay for its own settings. Ports add their pages to it. | platform |

## Known risks

Each risk names how the plan covers it.

| ID | Risk | Cover |
|---|---|---|
| R1 | "SDK use confined to one or two files" is not reachable for most GameCube games. Twilight Princess makes about 2,240 GX calls from game code outside JSystem. | D14 and Q1: the seam is the middleware plus an audited list of game files |
| R2 | GameCube knowledge cannot be avoided: assets carry GX display lists, register state and tiled textures | Confined to `formats/gx` (D1) |
| R3 | 64-bit and endianness work is larger than graphics work for most ports | D16, the schema tool, transitional 32-bit builds |
| R4 | GPU readbacks affect gameplay (`GXPeekZ` in Twilight Princess) | Depth and occlusion queries; synchronous reads at 1x for validation |
| R5 | Floating-point results differ from the original | Compiler flags, `fmaf` where the original fused, determinism tests |
| R6 | Inline assembly without a C fallback: about 60 blocks in Twilight Princess, about 4,400 lines in Animal Crossing's NES emulator | C equivalents through `legacy_math`; unsupported features declared |
| R7 | Interpolation fails where identity is missing or reused | Three identity sources, forget on destroy, snaps with causes, overlay heat map |
| R8 | Middleware versions differ between games | Kits split into shared format-level code and per-game glue |
| R9 | Switch shaders exist only as compiled binaries. Translation tools carry legal and license risk. | Q5; offline translation in a separate tool, never in the library |
| R10 | FIFO logs and captures contain copyrighted game data | Corpus tier: local and private only. Public CI uses synthetic scenes. |
| R11 | Shader and pipeline permutations cause stutter | D11 and the pipeline cache; budgets check for blocking compiles |
| R12 | SDL_GPU is young and missing features | Workarounds in [rendering.md](rendering.md); upstream fixes where possible |
| R13 | Port branches drift from upstream decompilations | Per-file substitution, minimal edits, edits tagged by kind |
| R14 | The scope is large for a small team | Risk-first milestone order; the oracle in M3 before any port |
| R15 | aurora-based ports (Dusklight, melee-pc) already exist, some with interpolation | sonarlib's difference must show in results: the same features for every game without per-game rendering code, validated against Dolphin |
| R16 | Interpolation adds up to one tick of latency | Off by default; "Off" mode presents without delay |
