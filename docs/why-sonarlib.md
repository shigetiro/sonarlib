# Why sonarlib

This page says why a port runs a game's decompiled code natively on a runtime library, rather than emulating the
console or translating its SDK calls, and where that approach stops. [Porting a game](porting.md) shows how.

## A native runtime layer

A port compiles the decompiled game for the host. Where the game met the hardware, the port calls sonarlib's native
modules instead, at seams. The library owns what decides when and where work happens: the clocks, the game's threads,
its memory, its files and saves, the mixer and the GPU.

Each tick the game records a frame that states what the scene is: the objects drawn, each with an identity, their
world transforms with the camera kept apart in each view, their materials, the lights and the copies between targets.
A layer that translates GX calls sees matrices already multiplied by the camera, and an emulator sees memory and a
command stream; rebuilding objects, cameras and lights from those takes code for each game. sonarlib reads them from
the frame, so its features work the same for every port.

## Seams and kits

Kits replace the hardware-facing functions of the game's middleware, such as JSystem's J2D or emu64's display-list
processor, and seam files replace the game's own files that call GX directly
([The three seams](porting.md#the-three-seams)). Both draw with `sonar/render.h`. A kit compiles the display lists,
shapes and model trees its middleware draws from into models, textures and materials once, and each tick records
instances of them. A display list the game builds while it runs is data that a kit decodes, so an EFB copy becomes
the renderer's copy and nothing is replayed as console commands.

Each GX material compiles into native shaders of its own, which do that material's work and nothing else. A general
shader that interprets materials remains as a temporary fallback: while a material's own shaders compile, on
Direct3D 12 and Metal, and with `sonar.video.specialized_shaders` off.

The Dolphin SDK kit defines the SDK's OS, VI, PAD, CARD, DVD, AR, AI and DSP functions once, under the SDK's names,
on the library's modules ([The Dolphin SDK kit](kits-and-formats.md#the-dolphin-sdk-kit)). It is glue, not an
emulation of the hardware, and it has no GX.

## What a port gains

The game ticks at its own rate and the window presents at any rate. Each image blends the two latest frames by the
identities and transforms they record, so motion is smooth at any display rate
([Ticks, frames and interpolation](time-and-frames.md)). The same frames give every port any window size, a HUD
scaled apart from the game view, render scaling, antialiasing, lighting and shadows, each with a setting that turns it
off; the `original` preset turns them all off ([Video settings](video-settings.md)).

In deterministic mode every time source the game can observe is virtual, so the same input gives the same frames and
state on every run. Recordings replay a run, the null sinks run it headless, and state hashes and frames compared with
Dolphin check it ([Testing a port](testing.md)). A decompilation project gains too: a sanitizer build replaying a
recording finds reads the console tolerated, and a 64-bit build exposes wrong types that still match, such as
integers that hold pointers.

## Design rules

| Rule the API holds ports and kits to | What it makes possible |
|---|---|
| Views carry the camera, and kits record world transforms | Interpolation, per-pixel lighting, shadows, widescreen |
| Lights are frame objects with identities | Lighting and shadows blended between ticks |
| The frame records copies between targets | Copies that follow the render scale and stay on the GPU |
| Game code runs once a tick; the work for each image is the library's | Any display rate at little CPU cost |
| Kits mark draws whose order does not matter (`SL_DRAW_ORDER_INDEPENDENT`) | Such draws drawn as instances of one draw |

## Limits

The game's tick rate never changes, since its movement, physics and timers are tuned per tick, and what game code
picks each tick, such as text and level of detail, changes only on ticks. A port can widen the game's cull for a wider
display, but objects the game never created, or deleted, cannot be drawn. The library has no depth or occlusion queries, so a port handles a game's `GXPeekZ` itself.
A recording replays the same run only on the same build.

sonarlib is at 0.x, and its API and ABI change between releases. Its kits cover GameCube games; Switch 1 and Switch 2
kits come next. There are no mods and no OpenGL backend yet. sonarlib is tested only on 64-bit Linux with Vulkan.
Windows, macOS, 32-bit, Direct3D 12 and Metal are build targets but untested.
