# Capabilities

Getting a decompiled game to run on a PC is the start, not the goal. This document lists what a runtime at sonarlib's layer makes possible beyond that: what each capability gives, why it needs this layer, what it costs a port, and where it stops.

## Why the layer matters

sonarlib sits lower than an SDK translation layer, and it sees more.

**Lower.** sonarlib owns the parts of the machine that decide when and where work happens:

- the simulation clock;
- the game's threads and interrupts;
- the memory arena;
- file reads;
- the audio hardware layer;
- the GPU.

**Sees more.** A recorded frame states what the scene is, across the two latest ticks:

- which objects are drawn, with identity;
- their world transforms, and the camera separately;
- their materials;
- the lights;
- the passes, through the copy graph.

A translation layer sees GX register writes and matrices already multiplied by the camera. Rebuilding objects, cameras and lights from that takes code for each game: Dusklight's interpolation handlers per subsystem are an example ([reference-projects.md](reference-projects.md)). An emulator sees less still: memory and a GPU command stream.

## Kinds of advantage

| Kind | Meaning |
|---|---|
| Structural | Needs sonarlib's ownership of time, threads, memory or the frame. Without that ownership, each port builds it with game-specific code, or it cannot be built at all. |
| Shared | A port could build it alone. sonarlib builds it once for every port, and a kit extends it to every game on that middleware. |
| Native | Comes from compiling the game natively against a library. Emulators offer some of it, more slowly or with less access to game state. |

## Summary

| Capability | Kind | Tier | Work per game | Milestone |
|---|---|---|---|---|
| Presentation at any rate, with the original tick rate | Structural | Presentation | Owner hook, snap sites | M4 |
| Small, fixed CPU cost per presented frame | Structural | — | None | M4 |
| Simulation, preparation, presentation and GPU work in parallel | Structural | — | None | M1, M4 |
| No format decoding for imported data, no shader stutter | Shared | — | None | M3 |
| Draw-only middleware work on the GPU | Shared | — | None | M6, M7 |
| Render scale, supersampling, dynamic resolution, upscaling | Shared | Presentation | None | M4, M6, M8 |
| Temporal anti-aliasing and upscaling | Structural | Presentation | None | M8 |
| Extra views: shadow maps, reflections, photo mode | Structural | Liberty | Culling hooks | M6, M8 |
| Draw classes without hand tagging | Structural | Liberty | Rule files only | M6, M8 |
| Per-pixel lighting from the game's own lights | Structural | Liberty | None | M6 |
| Ray-traced shadows, occlusion and reflections, by the hardware's ray queries through sonarlib's own SDL_GPU extension | Structural | Liberty | Culling hooks | M6 |
| Deterministic replays and headless runs | Structural | — | One registration call per structure in the state hash | M1, M5 |
| State dumps that name the first diverging variable | Structural | — | None | M1 |
| Snapshots: rewind, run-ahead, rollback | Structural | Liberty | The port keeps all game-visible state in the arena | Not planned; a port can opt in |
| Discrete surround and spatial audio | Shared | Liberty | None | Not scheduled |
| Sanitizer replays for decompilations | Native | — | None | M6 |
| Online play for local multiplayer games | Structural | Liberty | Session setup in the port | Not scheduled |
| Asset tools that render like the game | Shared | — | None | M3 |
| Saves in a modern store that import and export original files | Shared | — | Conversion at the card buffer, or a replaced save seam | M1, M6, M7 |
| Mods: data, scripts and native code, with services, events and function hooks | Shared | Liberty | Game services and events | M8 |
| Mods that run on every port | Shared | Liberty | None | M8 |
| Draw distance, level of detail, effect distance, distance fades and pop-in, fog | Shared | Presentation; Liberty for fog and draw-and-update | Culling and detail hooks | M8 |
| Camera and field-of-view changes | Structural | Liberty | Fixes per game | Not scheduled |

## Performance

### Where the time goes

The game's own code was written for a single 486 MHz core. Compiled natively for a current CPU, one tick of simulation is a small part of one core's time. What grows on a PC is everything that scales with the display:

- presented frames per second;
- pixels per frame;
- effects per pixel.

All of that is library code, so the library decides where it runs. The rule ([decisions.md](decisions.md) D32): the game thread does what the console's CPU did, once per tick: simulation and frame recording. Everything that scales with display rate, resolution or effects runs on the GPU or on worker threads, never on the game thread and never in game code.

### Per presented frame

Game code never runs per presented frame. Each tick's transforms are uploaded once, and a worker prepares a render list. Each presented frame then sets the blend factor and encodes that list; the vertex shader blends. The budget is under 1.5 ms of CPU for 5,000 draws, with zero heap allocations ([validation.md](validation.md)).

A port that re-runs game draw code for every presented frame pays the game's draw cost at every presented frame: at 360 Hz, twelve times a 30 Hz tick's worth. Dusklight works this way. M7 measures both on the same game.

Views encode into separate command buffers on worker threads, so shadow maps and reflections do not lengthen the main thread's frame. As built (17j), the shadow maps are drawn by the main pass's own batches, records and indirect arguments, in the present's command buffer before the main pass: a cascade adds a uniform and the batches' draw calls, and no record or job ([rendering.md](rendering.md), Classic materials, Shadows).

### Across cores

Interpolation already holds one tick of latency. Within it, every stage runs on its own core, and stages meet only at frame submission ([architecture.md](architecture.md)):

```
game thread    tick N+1: input, simulate, record
workers        prepare tick N's render list; decode, decompress, compile pipelines
main thread    present between ticks N-1 and N, at any rate
GPU            render presented frames
audio          mix on the device thread; middleware on the audio frame thread
```

### No format work for imported data

- **Textures** convert at import. CMPR becomes BC1 without re-encoding, so the GPU samples the original compressed data. Textures the game writes at runtime decode once, cached by content hash. So do textures a kit reads at runtime, such as those linked into Animal Crossing's executable, which emu64 reaches through display lists.
- **Meshes** convert at import into native vertex layouts and triangle lists.
- **Materials** are compiled, not interpreted. Core writes a classic material's own vertex and fragment shaders from the material IR when its first pipeline is made, so the GPU does that material's work alone, and no shader compiler ships and nothing is baked at import ([decisions.md](decisions.md) D47). Built in M6 steps 16b, 16c and 16w to 16y ([steps/m6-native-renderer.md](steps/m6-native-renderer.md)). As built (16c), on a GPU that takes SPIR-V each classic material draws with its own native shaders, lowered and made in the background while the game runs, the general shader drawing it until then; on Metal until 16w and on a GPU that takes only DXIL until 16x, one general shader still interprets every classic material ([rendering.md](rendering.md), Native shaders). From 16y nothing draws in a pipeline's place: a present waits for one still being made, and each wait is counted with its time, none allowed after warm-up ([validation.md](validation.md), Performance budgets).
- **Draw commands.** Outside display lists the game builds itself, no game code encodes a GPU command stream, and nothing decodes one. A kit's draw is a few handles. Game-built display lists decode once, cached by content hash.
- **Models.** Display lists and shapes the middleware read every frame compile once into retained models ([decisions.md](decisions.md) D43). Each tick a kit records instances of them, and their vertices never leave the GPU. emu64 transformed and lit every vertex on the CPU each frame and sent each triangle to GX; the kit records a few transforms per object.

### Middleware work on the GPU

Kits own the middleware's backend, so CPU work that only feeds drawing moves to the GPU, for every game on that middleware:

- **Envelope skinning.** Joint matrices upload once per tick, and weighted envelopes blend in the vertex shader.
- **Particles.** The kit records particle instances with identity: position, size, color, rotation. The GPU expands them into quads and interpolates them.
- **Interpolation.** Both ticks blend in the vertex shader.

This applies only to results the game never reads back. Joint matrices that gameplay also uses, such as a sword's position for collision, stay on the CPU, and the GPU gets a copy.

### GPU-driven rendering

- **Batching.** Draws that a kit marks order-independent, such as opaque geometry with depth writes, are sorted by pipeline, instanced, and submitted as indirect draws. Draws whose order matters keep their recorded order, because GameCube content depends on it, and neighbors among them that bind nothing new share indirect draws too, drawn in their order.
- **Culling for extra views.** Shadow cascades and reflection views cull the recorded draws in a compute pass that writes indirect arguments. As built (17j), each cascade draws every caster the game drew and the GPU clips what falls outside its square; culling by cascade waits for a step that finds the casters' vertices cost.
- **Pixels.** Render scale, dynamic resolution and temporal upscaling put pixel cost under the GPU budget. Dynamic resolution holds a frame-time target measured with fences.
- **Copies and readbacks.** Copies stay on the GPU. Readbacks are asynchronous queries answered a fixed number of ticks later, one by default. Synchronous readback is kept only for validation at 1x.

### Workers

- Asset import and runtime decoding.
- Archive decompression.
- Pipeline compilation.
- Render-list preparation and view encoding.
- Reads at host storage speed, with prefetch. Completions still follow console ordering: never before the call returns, and at the tick boundary in deterministic mode.
- Audio: voice decoding and mixing on their own threads, vectorized.

Matrix and vector helpers that replace the SDK's paired-single math have SIMD versions only where results stay bit-identical to the scalar helpers. The differential tests check this ([validation.md](validation.md)).

### Switch

Switch games already use several cores with real synchronization. Xenoblade 2's job system runs fibers on worker threads. Where a job system takes its worker count as a parameter, the kit sizes it to the host's cores.

### What stays serial

- **The game's simulation.** It runs on one thread under the CPU token, as on the console. Game logic shares global state everywhere, so splitting it is a rewrite, not a library feature. Natively it is fast enough that this rarely limits anything.
- **Draws whose order matters.** Most translucent geometry and all 2D.
- **Readbacks that gameplay waits on**, such as `GXPeekZ`.
- **OpenGL.** It lacks some of these paths. Capability flags report this, and the backend falls back to direct draws.

## Time

The runtime owns the tick clock, so time controls work for every game:

- **Any presentation rate.** pso-rewritten presents at 300 Hz and above while keeping 30 Hz ticks. sonarlib does the same for any game, without per-game handlers ([time-and-interpolation.md](time-and-interpolation.md)).
- **Slow motion.** The tick rate drops, and interpolation keeps motion smooth at the full display rate.
- **Fast forward.** Several ticks run per presented frame.
- **Frame advance and pause.** One tick per key press. The presenter keeps rendering while the game is paused, for photo mode.
- **Latency.** Input is sampled at the tick deadline. With interpolation off, no latency is added.

## Rendering

### Resolution and image quality

- **Any window size and aspect.** A window dragged or resized to 4:3, 16:9, ultrawide or any size between, or switched to fullscreen, lays out again from the next present: the 3D views widen with their vertical field of view kept, and menus, text and HUD keep their anchored places. A setting keeps the original 4:3, pillarboxed ([rendering.md](rendering.md), Logical coordinates, resolution and widescreen).
- **UI scale.** Menus, text and HUD stand at the window's own edges at any size and aspect and scale apart from the 3D view, by a setting.
- **Render scale** with copies that scale: the copy graph says which copies are screen-sized. As built, a followed window at the default draws at its own box, the display letterboxed in it, so the GPU draws only the pixels shown: 1920 × 1079 at 1080p, not the whole scale's 2562 × 1440. A whole render scale set draws that scale's target, and supersampling a whole multiple of the box. Copies keep the whole scale's size ([rendering.md](rendering.md), The window followed).
- **Dynamic resolution** against the display's frame time, measured by fences. As built, the draw scale falls between whole numbers from its ceiling, the whole target's, while the GPU misses the window's rate, and rises back as it can; `sonar.video.dynamic_resolution`, off by default, is the ceiling's picture byte for byte ([rendering.md](rendering.md), Dynamic resolution).
- **Spatial upscalers** and sharpening.
- **Temporal anti-aliasing and upscaling** from motion vectors. Identity gives every tagged draw its previous transform, so motion vectors need no game code. The 2D layer composites after upscaling and is never smeared.
- **Vendor upscalers** (DLSS, XeSS, FSR 4) load as plugins under the license permission in [decisions.md](decisions.md) D28.
- **HDR output.**

### Extra views of a recorded frame

A recorded frame can be rendered again from another camera, within the same tick:

- shadow maps from the frame's own lights; as built (17j), cascaded maps from its key light, the brightest far one, with off, low, medium and high ([rendering.md](rendering.md), Classic materials, Shadows);
- planar reflections for water and floors;
- reflection probes;
- photo mode with a free camera;
- side-by-side comparison, with enhancements on and off in one window;
- stereo views, with head tracking applied at display rate. This is possible but not planned.

This works because a view carries its camera, and kits record world transforms ([decisions.md](decisions.md) D30). GX receives matrices already multiplied by the camera, so a translation layer has no camera to replace without knowing each game.

**Limit.** The game culls objects against its own camera. Another camera can show holes where culled objects should be. Culling hooks in kits and ports cover this, and extra views are limited to the angles those hooks cover ([decisions.md](decisions.md) R19). As built (17j), a caster the game did not draw, as a tree just off the screen, casts nothing until D40's hooks (M8).

### Scene understanding

Shadows, reflections and lights need to know what each draw is. pso-rewritten tagged surfaces by hand. sonarlib derives a class and flags for each draw from four sources:

1. the hardware model;
2. kits;
3. analysis;
4. rule files, which are data that a tool proposes and the overlay edits live; as built (17h), files of texture names in `user:classes`, which the overlay's Classes page shows and reloads, the tool and the editing later.

Per-game code is never one of the sources. As built (17h), core finds the classes only while something reads them: the Classes page, a hidden class, a goldens run, added lights (17i), shadows (17j), and later the other effects that read them. Off, they cost a check. [rendering.md](rendering.md#scene-understanding) has the details. M6's steps 17h to 17m build the classes, and the lighting, shadows, reflections and rays that read them ([their overview](steps/m6-17h-to-17m.md)).

### Ray tracing

Shadows, occlusion and reflections can be traced as rays against the scene's own geometry, which sonarlib keeps on the GPU as retained models (D43). SDL_GPU gives no access to the GPU's ray-tracing hardware, so sonarlib adds the hardware's ray queries to SDL_GPU itself, as an extension of its own for Vulkan, Direct3D 12 and Metal alike, and effects cast rays through one trace interface (M6 steps 17l and 17m; [rendering.md](rendering.md), Ray tracing). Rays see only what the game drew this tick, as extra views do, and culling hooks widen it (R19).

### Lighting and materials

- **Per-pixel lighting.** The GameCube lit per vertex. The frame holds the game's lights and which materials they affect, so the same lights can light per pixel. As built (M6 step 17i), each compiled material lights its channels at each pixel from interpolated normals, normals are made for a mesh that has none, and draws the classes find giving light add lights of their own, binned in cells of each view ([rendering.md](rendering.md#classic-materials), Per-pixel lighting, Made normals and Added lights), each by a setting off by default.
- **Replacement assets.** Textures by content hash. Meshes and materials by asset identity, through the importer.
- **Physically based layers.** Replacement textures can bring normal and roughness maps, used when per-pixel lighting is on.

### Camera and field of view

A view carries its camera, so the presenter can change field of view, aspect ratio and camera position without game code. Each game still needs fixes: culling, HUD markers that game code projects from 3D positions, level-of-detail and billboard choices made for the game's own camera, and gameplay that reads the camera, such as aiming. These changes are Liberty tier and not scheduled. Resolution and widescreen need none of this; they are covered in [rendering.md](rendering.md).

## Audio

- **Discrete surround.** The voice engine receives each voice's left, right and surround levels before any matrix encoding. For games that mixed in surround, 4.0 or 5.1 output places voices on real channels instead of decoding a matrixed stereo signal.
- **Spatial audio.** Where the middleware tracks 3D sound sources, the kit passes positions to a spatial renderer, such as an HRTF for headphones.
- **Independent of video.** The mix runs on audio time. Frame rate, interpolation and dropped frames never affect it.
- **Resampling.** High-quality windowed sinc in the Liberty tier.
- **Replacement.** Music and sounds replaced by the middleware's own IDs, through streamed sources.

## Simulation

### Replays and headless runs

Deterministic mode ([decisions.md](decisions.md) D29) puts every time source the game can observe on virtual time. The same inputs then give the same state on every run and every host. From that, for any game that passes the hash matrix:

- **Replays and input movies.**
- **Delay-based online play** for local multiplayer games, by exchanging inputs per tick. All players need the same build.
- **Headless runs.** With frames recorded to the null render sink, no GPU, and the null audio sink, simulation runs as fast as the CPU allows. Uses include the replay corpus in CI, bots, tool-assisted runs, and search.

Emulators also offer input movies and netplay. The native difference is speed, and access to named game state.

### State dumps

At a chosen tick, sonarlib writes the game's global data and its arena to a file. A tool compares two dumps by symbol, comparing pointers by what they point to. When the hash matrix disagrees between hosts, or a change to the floating-point rules alters results, this names the first variable that differs, not only the tick ([decisions.md](decisions.md) D31). Dumps are read-only and place no rules on ports: state a port keeps elsewhere is simply not compared.

### Snapshots

Restoring state, for rewind, run-ahead, rollback online play or save states, is not planned. It needs every piece of state the game can observe in memory that sonarlib can copy back:

- game thread stacks in the arena, which means fibers instead of host threads ([decisions.md](decisions.md) D33);
- save and restore for every library object a game uses: threads, queues, alarms, pending reads, voices, input;
- a rule that every port feature keeps its game-visible state in the arena, never in host allocations or third-party libraries.

The last two are permanent costs. Every library object added later needs save, restore and tests, and every port follows the rule whether or not it ships rewind. A port that wants snapshots can add them for itself: a fiber backend fits behind the same thread interface, and only that port takes on the rule.

## Decompilation projects

- **Sanitizer replays.** The native build replays input movies under address and undefined-behavior sanitizers. That finds out-of-bounds reads, uninitialized reads, and other code that the console tolerated. Replaying cleanly is a quality level beyond matching, and a decompilation can report it next to match progress.
- **Type errors.** Widening to 64 bits exposes wrong types that still match, such as integers holding pointers.
- **Asset tools.** `formats/` and the kits load models, materials, textures and audio exactly as the game does. Viewers and exporters built on them render like the game, validated against Dolphin.
- **A tested GX specification.** The synthetic scenes and FIFO-log oracle results form an executable description of GX behavior that other projects can use ([validation.md](validation.md)).
- **Upstream fixes.** A port is a branch of the decompilation that keeps the matching build working, so its fixes merge back ([decisions.md](decisions.md) D15).

## Modding and tools

- **One mod system for every port.** The loader, manifests, sandboxed scripts, services, events, function hooks, hot reload and the mod manager are library code ([platform.md](platform.md)). A port adds only its game services and events. Dusklight's mod system is about 23,000 lines, of which about four fifths name no game type; with sonarlib, each port writes only the last fifth.
- **Mods across games.** A mod that uses only sonarlib and kit services, such as a photo mode, a free camera, an input display or a speedrun timer, runs on every port built on them.
- **Mods get the library's features.** Mod content drawn through kits or the API interpolates, scales and gets classes like the game's. Mods are recorded with replays and saves, and network input to a mod is recorded per tick, so replays and online play keep working with mods on.
- **Data mods in one format.** The same formats for every game: texture packs, asset replacement, rule files and audio packs, through the virtual file system. Files in the disc's formats are imported when the mod is installed, so mods made for the original game work.
- **Saves.** A save manager imports and exports original card files and card images, so saves move between the port, Dolphin and a console.
- **Semantic frame inspector.** Each draw shows its owner object, middleware object name, class, material as combiner stages, textures, and tick. A GPU debugger sees only API calls.
- **Profiling.** Per-tick and per-frame timings, and heap views of the game's own heaps, which kits know how to read.

## Platforms

- **Handhelds and laptops.** CPU cost per presented frame is small, and the Capped presentation mode limits the rate to save battery.
- **One feature set** across GameCube, Wii and Switch ports.
- **Rewrites.** Programs with their own renderer, like pso-rewritten, use state-sampling presentation and still get the clock, pacing, audio and post-processing.
- **SDL3 reach.** Windows, Linux and macOS, with mobile possible later.

## Ports that change the game

A port does not have to be a copy of the original ([decisions.md](decisions.md) D34). It can change rules, add content, add systems, or replace whole parts, the way pso-rewritten replaced its renderer. What it keeps:

| Still works | Why |
|---|---|
| Any presentation rate, render scale, upscaling, scene features | They read the recorded frame, not the original's rules. New content drawn through kits or the sonarlib API gets identity and classes like original content. |
| Replays, online play, headless runs, state dumps | They need only native determinism: the same build gives the same state on every host. |
| The performance model | New systems run as game code per tick. Port code that does not touch game state can run on workers. |

What it gives up is parity with the original for what it changed. Dolphin traces and goldens stop applying there, and those parts are Liberty, not Exact.

## Limits

- **Logic tick rate.** Raising the game's own tick rate is never generic. Movement, physics and timers are tuned per tick.
- **Culling.** Extra views, camera changes and draw distance need culling hooks (R19). Where one check gates both drawing and simulation, draw distance either draws objects the game does not update, or changes gameplay ([rendering.md](rendering.md)).
- **Pop-in.** Objects the game has not created yet, or has deleted, cannot be drawn, whatever the draw distance or fade setting.
- **Gameplay readbacks.** `GXPeekZ` answers arrive a fixed number of ticks late (one by default), or synchronously at 1x.
- **Discrete outputs** stay at tick rate: text, flipbook frames, animation and level-of-detail choices made by game code.
- **Transitional front end.** Draws through the GX front end ([decisions.md](decisions.md) D20) carry camera-multiplied matrices and no kit class. They get analysis and rule-file classes only, and extra views skip them until the seam is converted.
- **Same build.** Online play and replays shared between machines need identical builds that pass the hash matrix on every host involved.
- **Native mods** are tied to the port build they were compiled against ([decisions.md](decisions.md) R20). Script and data mods are not. Platforms that forbid loading code, such as iOS and consoles, run script and data mods only.
- **Cheat codes.** Gecko and Action Replay codes write to console addresses. Emulators honor them, and so can static recompilations, which keep console memory. A source port's data has host addresses and native layout, so the codes do nothing; their effects come back as script mods or settings.

## Design constraints

These must hold from the start, or the capabilities above become rewrites later.

| Constraint | Enables | Recorded in |
|---|---|---|
| Views carry the camera; kits record world transforms | Extra views, motion vectors, per-pixel lighting, camera changes | D30, [rendering.md](rendering.md) |
| Lights are frame objects with identity | Shadow maps, per-pixel lighting | D30 |
| The frame records the copy graph | Copies that scale, reflection detection | D30, [rendering.md](rendering.md) |
| Each draw has a class and flags, found from what its frame records whenever something reads them | Scene features without hand tagging | D30 |
| Game thread work is per tick only; display-scaled work is library code | Any rate, low CPU per presented frame, GPU-driven paths | D32 |
| Kits mark order-independent draws, and middleware results the game never reads | Batching, indirect draws, skinning and particles on the GPU | D32 |
| Deterministic mode | Replays, online play, headless runs, determinism tests | D29, [platform.md](platform.md) |
| Handles with generations, release deferred while queued frames use them | Asynchronous preparation, blending between ticks | [architecture.md](architecture.md) |
| The thread interface hides the backend | A fiber backend later, for a port that wants snapshots | D33 |
| Upscaler plugin interface | Vendor upscalers | D28 |
| Events as one-line macros at seams; port builds with patchable function entries; the mod set recorded with replays | Mods that survive port updates, function hooks on every desktop platform, replays with mods on | D37, [platform.md](platform.md) |
| Save data kept in the console's layout, with additions in sections of their own | Export to original files, saves independent of host and pointer size | D36 |
| Culling hooks return the game's result and the drawing result separately | Widescreen, extra views and draw distance, without changing simulation | D40, R19, [rendering.md](rendering.md) |
