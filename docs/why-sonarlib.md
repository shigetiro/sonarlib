# Why sonarlib

This page says what sonarlib is for: why a port runs the game's code natively on a runtime library instead of
emulating the console's hardware or translating its SDK calls, what a port gains from that, and where the approach
stops. It is for anyone deciding how to port a decompiled game. [Porting a game](porting.md) shows how.

## A native runtime layer

A port compiles the decompiled game's code for the host. Where the game met the hardware, the port calls sonarlib's
native modules instead, at seams. sonarlib does not emulate the console's machinery, and it does not translate,
emulate or interpret GX.

The library owns the parts of the machine that decide when and where work happens:

- the tick clock and the retrace clock;
- the game's threads and interrupts;
- main memory, ARAM and the game's heaps;
- file reads and saves;
- the voices and the mixer;
- the GPU.

A frame the game records states what the scene is, across the two latest ticks:

- which objects are drawn, each with an identity;
- their world transforms, with the camera kept apart in each view;
- their materials;
- the lights;
- the copies between targets.

A layer that translates GX calls sees register writes and matrices already multiplied by the camera, and an emulator
sees memory and a GPU command stream. Rebuilding objects, cameras and lights from those takes code for each game.
sonarlib gets them from the frame, so the features below work the same for every port.

## Seams and kits

A port replaces the game's rendering at two kinds of seam ([The three seams](porting.md#the-three-seams)):

- **Kits** replace the hardware-facing functions of the game's middleware, such as JSystem's J2D or emu64's display-list
  processor.
- **Seam files** replace the game's own files that call GX directly.

Both draw with `sonar/render.h`, directly or through a kit ([Rendering](rendering.md#seams-kits-and-the-renderer)):

- A kit compiles what its middleware draws from, its display lists, shapes and model trees, into models, textures and
  materials once, and each tick records instances of them. Geometry the game makes anew each tick is recorded as a
  frame mesh with its draw. By design no kit translates draws one at a time. As built, two still fall short of it:
  JSystem's J2D records each quad or line as a draw of its own, and emu64 draws the display lists the game builds
  while it runs as frame meshes it works out on the CPU, instead of models. Both are to be compiled as the rest is.
- A display list the game builds while it runs is data. A kit decodes it with the GX format module's stateless decoder
  and records what it asks for as the renderer's own operation: an EFB copy becomes the renderer's copy. Nothing is
  replayed as console commands.
- Each GX material compiles into native shaders of its own, which do that material's work and nothing else. By design
  a material is never interpreted on the GPU. As built, a general shader still draws a material while its own shaders
  are being made, where they cannot be made, on Direct3D 12 and Metal, and every material while specialized shaders are
  off: with `sonar.video.specialized_shaders` off, or with no window bound until a development call turns them on
  ([How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it)). The
  general shader is an interpreter, which goes against the library's design: a temporary fallback, planned for removal
  together with the `sonar.video.specialized_shaders` setting.

The Dolphin SDK kit defines the SDK's OS, VI, PAD, CARD, DVD, AR, AI and DSP functions, and a few smaller libraries,
once, under the SDK's names, on sonarlib's native modules
([The Dolphin SDK kit](kits-and-formats.md#the-dolphin-sdk-kit)). It is thin glue, not an emulation of the hardware,
and it has no GX. A port has no GX layer to fall back on: the GX front end in the
development API is a reference for tests ([Testing a port](testing.md#the-gx-front-end)).

## What a port gains

### Time

The game ticks at its own rate, and the window presents at any rate. Each image blends the two latest ticks, by the
identities and world transforms the frame records, so motion is smooth at any display rate without code for each
game; a port supplies the identities. With interpolation off, each image shows the latest tick
([Ticks, frames and interpolation](time-and-frames.md#interpolation)).

### Rendering

The library draws the game's picture for the host's window ([Video settings](video-settings.md)):

- any window size and aspect, widescreen, and the game's 2D scaled apart from the game view;
- render scale, supersampling, multisampling and dynamic resolution;
- SMAA, scaling filters including FSR 1, and RCAS sharpening;
- texture packs, generated mipmaps and anisotropic filtering;
- bloom, ambient occlusion, per-pixel lighting, made normals, added lights and shadows from the key light.

Every enhancement has a setting that turns it off, and the Exact tier computes classic materials in GX's 8-bit steps,
as Dolphin does ([Fidelity tiers](rendering.md#fidelity-tiers)). Draws get classes from what the frame records, so
lighting and shadows need no tagging by hand; a rule file corrects a class where needed
([Draw classes and rule files](rendering.md#draw-classes-and-rule-files)).

### Audio

The mix runs on audio time, in audio frames of its own: the display rate, interpolation and dropped frames never change
it. The voice engine plays the console's sample formats with the console's parameters, and a windowed sinc resamples
the mix, or in the Liberty tier each voice, to the device's rate ([Audio](audio.md)).

### Simulation

In deterministic mode every time source the game can observe is virtual, so the same inputs give the same ticks,
frames and state on every run ([Deterministic and paced runs](time-and-frames.md#deterministic-and-paced-runs)). From
that:

- **Replays.** An input recording plays the run again
  ([Recording and replay](windows-and-input.md#recording-and-replay)).
- **Headless runs.** With the null render sink and the null audio sink there is no window, GPU or audio device, and the
  run goes as fast as the host can run the game.
- **Tests.** State hashes, state dumps and frames compared with Dolphin's check a port run by run
  ([Testing a port](testing.md)).

### Decompilation projects

- **Sanitizers.** A port built with AddressSanitizer and UndefinedBehaviorSanitizer replays a recording and finds
  out-of-bounds reads, uninitialized reads and other code the console tolerated.
- **Type errors.** A 64-bit build exposes wrong types that still match on the console, such as integers that hold
  pointers ([64-bit and endianness](porting.md#64-bit-and-endianness)).
- **Asset tools.** `sl-disc`, the importer and the format modules read disc images and GX's textures, display lists
  and materials, for a project's own tools ([Assets and the importer](porting.md#assets-and-the-importer)).
- **Saves.** `sl-card` moves saves between a port, Dolphin and a console
  ([Moving saves](files-and-saves.md#moving-saves)).

## Limits

- **The tick rate.** The game's own tick rate never changes. Its movement, physics and timers are tuned per tick.
- **What stays at tick rate.** Text, flipbook frames, animation keyframes and level-of-detail choices made by game code
  change only on ticks ([What stays at tick rate](time-and-frames.md#what-stays-at-tick-rate)).
- **Culling.** The game culls by its own frame and distances. A port can widen that cull for drawing at a wider
  display's edges ([Culling at the wider edges](rendering.md#culling-at-the-wider-edges)) and draw what the game hid
  by its distance out to the far plane ([Distance and detail](rendering.md#distance-and-detail)), but objects the
  game has not created, or has deleted, cannot be drawn.
- **Reading pixels back.** The library has no depth or occlusion queries: a port whose game reads the framebuffer with
  `GXPeekZ` or similar handles that read itself ([Reading pixels back](rendering.md#reading-pixels-back)).
- **The same build.** A recording replays the same run only on the same build. Replays across hosts and compilers are
  not tested.
- **Cheat codes.** Gecko and Action Replay codes write to console addresses. A port's data has host addresses and its
  own layout, so the codes do nothing.

## Design constraints

The features above rest on rules that the API holds every port and kit to:

| Constraint | What it makes possible |
|---|---|
| Views carry the camera, and kits record world transforms | Interpolation, per-pixel lighting, shadows, widescreen |
| Lights are frame objects with identities | Per-pixel lighting, added lights and shadows, blended between ticks |
| The frame records copies between targets | Copies that follow the render scale and stay on the GPU |
| Each draw has a class and flags, found from what the frame records | Enhancements without tagging by hand |
| Game code runs once a tick; work for each image is library code | Any display rate, with little CPU time for each image |
| Kits mark draws whose order does not matter (`SL_DRAW_ORDER_INDEPENDENT`) | Such draws drawn together, as instances of one draw |
| Deterministic mode | Replays, headless runs and determinism tests |
| Handles detect released resources, and a release waits until no queued frame uses the resource | Frames prepared on a worker and blended between ticks |
| Card files keep the console's layout | Saves that move to Dolphin and a console |

## What is not there yet

sonarlib is in early development, and its API and ABI still change from release to release. Its kits cover GameCube
games; kits for Switch 1 and Switch 2 games come next. There is no support for mods, no snapshots of a running game
and no OpenGL backend yet, and ray tracing is limited to shadows on Vulkan. sonarlib is tested on 64-bit Linux with
SDL_GPU's Vulkan backend; Windows, macOS, 32-bit hosts, Direct3D 12 and Metal are targets of the build but are not
tested.
