# Step specs

A milestone with a step table is built one step at a time ([roadmap.md](../roadmap.md), How a step is built), and each step's spec is a file here, named by its milestone and step: `m6-12b.md` is M6's step 12b. An overview of a group of steps is named by its first and last steps, as `m6-7a-to-7h.md` is, or by its topic where its steps are not one run, as `m6-presentation.md` is. A step's row in the roadmap's table is part of its spec, and links to its file. A spec is written before its step starts, in a document change of its own, and a gap its build finds is settled in the file.

A built step's spec stays as it was built, but for its step numbers ([Numbers before 2026-11-11](#numbers-before-2026-11-11)). It says what the step was to do and prove, not what the library does today: that is in the other documents, which each step changes in its own commit.

Each spec is the whole of its step ([How a step is built](../roadmap.md#how-a-step-is-built)). "As emu64 does" names the function of that name in the decompilation's `src/static/libforest/emu64/emu64.c` (`seg2k0` is in `emu64_utility.c` beside it), on ac-decomp-sonar's `port` branch, which the step follows as its source reads; a test's expected values are worked out by hand from that source, never taken from a run of the code under test. Paths are sonarlib's unless they say otherwise.

## M6: first port, Animal Crossing

The steps' rows, which say what each step proves and which are built, are in the table of steps in [roadmap.md](../roadmap.md#steps). An overview covers a group of steps: why the step was split, and what was found and decided for all of them. Steps are numbered in the order they are built, and this list is in that order, as that table is. A step it does not list is not specified yet: that table has its row, and its group's overview, if it has one, has what is decided for it so far.

| Step | Spec |
|---|---|
| 2a | [Rigid skinning on the GPU sink](m6-2a.md) |
| 2b | [Models and instances in core](m6-2b.md) |
| 2c | [A material's depth offset](m6-2c.md) |
| 2d | [Normal matrices](m6-2d.md) |
| 3 | [Emu64's draw state](m6-3.md) |
| 4a | [Emu64's compiler](m6-4a.md) |
| 4b | [Emu64's replay](m6-4b.md) |
| 5 | [Emu64's recorder](m6-5.md) |
| 6a | [Emu64's entry points on the kit](m6-6a.md) |
| 6b to 6n | [From packages to the first goldens](m6-6b-to-6n.md), the overview |
| 6b | [Packages](m6-6b.md) |
| 6c | [Animal Crossing's importer, for Town's first frame](m6-6c.md) |
| 6d | [`kits/vi` and `kits/pad`](m6-6d.md) |
| 6e | [Time while every game thread waits](m6-6e.md) |
| 6f | [The port's program, to play's first frame](m6-6f.md) |
| 6g | [Emu64 on the kit](m6-6g.md) |
| 6h | [The GX seam](m6-6h.md) |
| 6i | [Frame captures](m6-6i.md) |
| 6j | [The emu64 differential test](m6-6j.md) |
| 6k | [A window](m6-6k.md) |
| 6l | [The game's sound](m6-6l.md) |
| 6m | [The boot jingle](m6-6m.md) |
| 6n | [The first port goldens](m6-6n.md) |
| 7a to 7h | [Merging in core](m6-7a-to-7h.md), the overview |
| 7a | [Draw counts in `sl_render_stats`](m6-7a.md) |
| 7b | [The port's measured run](m6-7b.md) |
| 7c | [Shared mesh buffers](m6-7c.md) |
| 7d | [Per-draw values in storage buffers](m6-7d.md) |
| 7e | [Presents in flight and GPU time](m6-7e.md) |
| 7f | [The combiner's GPU cost](m6-7f.md) |
| 7g | [Indirect draws](m6-7g.md) |
| 7h | [Uploads in the present's command buffer](m6-7h.md) |
| 8 | [Compiling at import (dropped)](m6-8.md) |
| 9a, 9b, 11a to 12g, 15b, 15c, 17g, 17n | [Presentation](m6-presentation.md), the overview |
| 9a | [A frame's time at its submit, and measured runs at a display's rate](m6-9a.md) |
| 9b | [Animal Crossing's identity and marks](m6-9b.md) |
| 10a to 10d | [Playing and saving](m6-10a-to-10d.md), the overview |
| 10a | [The player's platform](m6-10a.md) |
| 10b | [Card files in the console's bytes](m6-10b.md) |
| 10c | [Animal Crossing's saves](m6-10c.md) |
| 10d | [Moving saves between the port and Dolphin](m6-10d.md) |
| 11a | [The port's known faults](m6-11a.md) |
| 11b | [Replay scripts and the town replay](m6-11b.md) |
| 11c | [Deterministic windows](m6-11c.md) |
| 11d | [Recording live input](m6-11d.md) |
| 11e | [Saves in replays](m6-11e.md) |
| 11f | [Interpolation off](m6-11f.md) |
| 11g | [State hashes and dumps](m6-11g.md) |
| 12a | [The window followed](m6-12a.md) |
| 12b | [The 3D views widened](m6-12b.md) |
| 12c | [The culling hook](m6-12c.md) |
| 12d | [The 2D's place and scale](m6-12d.md) |
| 12e | [The 2D marked](m6-12e.md) |
| 12f | [The picture's settings and supersampling](m6-12f.md) |
| 12g | [Samples at runtime](m6-12g.md) |
| 13 | [Specialized shaders](m6-13.md) |
| 14a to 14g | [The port's build links no GX front end](m6-14a-to-14g.md), the overview |
| 14a | [The reference's own program](m6-14a.md) |
| 14b | [`m_play`'s copies through the emu64 kit](m6-14b.md) |
| 14c | [J2D through `kits/jsys`](m6-14c.md) |
| 14d | [A dropped frame's copies](m6-14d.md) |
| 14e | [`JUTResFont` through `kits/jsys`](m6-14e.md) |
| 14f | [Data that looks like a pointer](m6-14f.md) |
| 14g | [The frame without the front end](m6-14g.md) |
| 15a | [Specialized pipelines in the pipeline list](m6-15a.md) |
| 15b | [Dynamic resolution](m6-15b.md) |
| 15c | [The town replay extended](m6-15c.md) |
| 16a to 16c, 16w to 16y | [The native renderer](m6-native-renderer.md), the overview |
| 16a | [Follow mode exact](m6-16a.md) |
| 16b | [The IR and its SPIR-V writer](m6-16b.md) |
| 16c | [Classic materials native on SPIR-V](m6-16c.md) |
| 16d to 16h | [The frame's cost](m6-16d-to-16h.md), the overview |
| 16d | [The waits](m6-16d.md) |
| 16e | [The blend on the GPU](m6-16e.md) |
| 16f | [The frame's passes](m6-16f.md) |
| 16g | [Sampling](m6-16g.md) |
| 16h | [The tick's repeated work](m6-16h.md) |
| 16i to 16k | [The targets broken down](m6-16i-to-16k.md), the overview |
| 16i | [The draws' bindings (dropped)](m6-16i.md) |
| 16j | [The present's own work](m6-16j.md) |
| 16k | [The tick's work](m6-16k.md) |
| 16l to 16v | [The targets broken down again](m6-16l-to-16v.md), the overview |
| 16l | [No main pass drawn again at a latch that keeps the pair](m6-16l.md) |
| 16m | [The draws' textures by a pushed slot (dropped)](m6-16m.md) |
| 16n | [emu64's opaque draws in any order](m6-16n.md) |
| 16o | [A draw's values computed once a vertex](m6-16o.md) |
| 16p | [The combiner in floats](m6-16p.md) |
| 16q | [The tick's work kept where it repeats](m6-16q.md) |
| 16r | [A profile-guided build](m6-16r.md) |
| 16s | [The mix's resampler in vector lanes](m6-16s.md) |
| 16t | [emu64's calls held and its textures found once a task](m6-16t.md) |
| 16u | [No compute pass at a present (dropped)](m6-16u.md) |
| 16v | [A replay skipped where its inputs repeat (dropped)](m6-16v.md) |
| 17a | [Texture packs](m6-17a.md) |
| 17b | [The textures' detail](m6-17b.md) |
| 17c | [A pack's replacement before its levels](m6-17c.md) |
| 17d | [Bloom, ambient occlusion and presets](m6-17d.md) |
| 17e | [The occlusion by its horizons, and a faint bloom](m6-17e.md) |
| 17f | [The 2D at the window's own edges](m6-17f.md) |
| 17g | [The town's identity and marks](m6-17g.md) |
| 17h | [The scene's classes](m6-17h.md) |
| 17i | [Dynamic lighting](m6-17i.md) |
| 17h to 17m | [Lights, shadows, reflections and ray tracing](m6-17h-to-17m.md), the overview |

## M7: JSystem and Twilight Princess

The steps' rows are in [M7's steps](../roadmap.md#m7s-steps).

| Step | Spec |
|---|---|
| 1a to 1e | [The port layout](m7-port-layout.md), the overview |
| 1a | [The port layout's tools](m7-1a.md) |
| 1b | [Twilight Princess's repository](m7-1b.md) |
| 1c | [Phantasy Star Online's repository](m7-1c.md) |

## Phantasy Star Online: Project OSP

The steps' rows are in [roadmap.md](../roadmap.md#its-steps). A step's spec is `pso-<step>.md`.

| Step | Spec |
|---|---|
| 1 | [Project OSP's repository](pso-1.md) |
| 2 | [The host's headers](pso-2.md) |
| 3 | [The console's math](pso-3.md) |
| 4 | [The declarations made ready upstream](pso-4.md) |
| 5 | [The casts and the calls made clean upstream](pso-5.md) |
| 6 | [The Dolphin SDK's glue](pso-6.md) |
| 7a to 7e | [Every unit compiles and links](pso-7a-to-7e.md), the overview |
| 7a | [The functions only in assembly](pso-7a.md) |

## The overlay on RmlUi

The steps' rows are in [roadmap.md](../roadmap.md#the-overlay-on-rmlui).

| Step | Spec |
|---|---|
| ui-1 | [RmlUi in place of Dear ImGui](ui-1.md) |
| ui-2 | [A setting's presentation](ui-2.md) |
| ui-3 | [A port's control of the overlay](ui-3.md) |
| ui-4 | [Effects](ui-4.md) |
| ui-5 | [The HUD, toasts, saves' pictures and the pad's glyphs](ui-5.md) |

## Numbers before 2026-11-11

Until 2026-11-11 a step kept the number it was first given, so steps put before others had numbers out of order. M6's steps after 9b were renumbered then in the order they were built, and the documents, the code's comments and the port's notes and tests use the new numbers. Commit messages and other records from before use the old ones:

| Old | New |
|---|---|
| 11a, 11b, 11c, 11d | 10a to 10d |
| 9f0, 9f1, 9f2a, 9f2b, 9f2c, 9f3a, 9f3b | 11a to 11g |
| 9c1, 9c2, 9c3, 9d1, 9d2, 9e1, 9e2 | 12a to 12g |
| 12a | 13 |
| 10a, 10b, 10c, 10b2, 10d, 9f3c, 10e | 14a to 14g |
| 12b, 9e3, 9f4a | 15a to 15c |
| 13a to 13g | 16a to 16g |
| 9f4b, 9f4c | 17a, 17b |

The overviews `m6-9a-to-9f.md`, `m6-11a-to-11d.md`, `m6-10a-to-10e.md` and `m6-13a-to-13g.md` became `m6-presentation.md`, `m6-10a-to-10d.md`, `m6-14a-to-14g.md` and `m6-16a-to-16g.md`.

## Numbers before 2026-11-13

On 2026-11-13 the frame's cost, 16d to 16h, was put after 16c, before the native renderer's steps not yet built ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 16d, 16e, 16f | 16i, 16j, 16k |
| 16g's first clear | 16f's |
| 16g's sampling and early depth | 16g's, in the frame's cost |

The overview `m6-16a-to-16g.md` became `m6-native-renderer.md`. Commit 62fea8d's "16g" for the first clear's load op is the old number.

## Numbers before 2026-11-14

On 2026-11-14 the targets broken down, 16i to 16k, were put after 16h, before the native renderer's last steps ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 16i, 16j, 16k | 16l, 16m, 16n |

Records from 2026-11-13 to 2026-11-14 that name 16i to 16k mean Metal, DXIL and the general shader's deletion.

## Numbers before 2026-11-15

On 2026-11-15 the targets broken down again, 16l to 16n, were put after 16k, before the native renderer's last steps ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 16l, 16m, 16n | 16o, 16p, 16q |

Records from 2026-11-14 to 2026-11-15 that name 16l to 16n mean Metal, DXIL and the general shader's deletion.

## Numbers before 16l's insertion

Later on 2026-11-15 a step found in the town walk's profile, a main pass drawn again at a latch that keeps the pair, was put first in the group as 16l, before the draws' textures ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16l, 16m, 16n | 16m, 16n, 16o |
| 16o, 16p, 16q | 16p, 16q, 16r |

Records between commit 5fa5bdd and this change that name 16l to 16q mean the steps one letter later.

## Numbers before 16n's insertion

Later on 2026-11-15, after 16m's prototype, a step found in the town walk played, emu64's opaque draws in any order, was put after 16m as 16n, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16n, 16o | 16o, 16p |
| 16p, 16q, 16r | 16q, 16r, 16s |

The overview `m6-16l-to-16o.md` became `m6-16l-to-16v.md`. Records between commit 72100e1 and this change that name 16n to 16r mean the steps one letter later.

## Numbers before 16o's insertion

Later on 2026-11-15, after 16n, a step found in the town's shaders, a draw's values computed once a vertex, was put after 16n as 16o, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16o, 16p | 16p, 16q |
| 16q, 16r, 16s | 16r, 16s, 16t |

The overview `m6-16l-to-16p.md` became `m6-16l-to-16v.md`. Records between commit 421f9d2 and this change that name 16o to 16s mean the steps one letter later.

## Numbers before 16p's insertion

Later on 2026-11-15, after 16o, a step found in the same shaders, the combiner in floats, was put after 16o as 16p, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16p, 16q | 16q, 16r |
| 16r, 16s, 16t | 16s, 16t, 16u |

The overview `m6-16l-to-16q.md` became `m6-16l-to-16v.md`. Records between commit f6d3eea and this change that name 16p to 16t mean the steps one letter later.

## Numbers before 16q's insertion

On 2026-11-16, after 16p, a step found in the town walk's CPU profile, the tick's work kept where it repeats, was put after 16p as 16q, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16q, 16r | 16r, 16s |
| 16s, 16t, 16u | 16t, 16u, 16v |

The overview `m6-16l-to-16r.md` became `m6-16l-to-16v.md`. Records between commit b26e426 and this change that name 16q to 16u mean the steps one letter later.

## Numbers before 16r's insertion

On 2026-11-16, after 16q, a step found in the same profile, a profile-guided build, was put after 16q as 16r, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16r, 16s | 16s, 16t |
| 16t, 16u, 16v | 16u, 16v, 16w |

The overview `m6-16l-to-16s.md` became `m6-16l-to-16v.md`. Records between commit af577a0 and this change that name 16r to 16v mean the steps one letter later.

## Numbers before 16s's insertion

On 2026-11-16, after 16r, a step found in the same profile's mix, the mix's resampler in vector lanes, was put after 16r as 16s, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16s, 16t | 16t, 16u |
| 16u, 16v, 16w | 16v, 16w, 16x |

The overview `m6-16l-to-16t.md` became `m6-16l-to-16v.md`. Records between commit 83d9df4 and this change that name 16s to 16w mean the steps one letter later.

## Numbers before 16t's insertion

On 2026-11-16, after 16s, a step found in the same profile's game's thread, emu64's calls held and its textures found once a task, was put after 16s as 16t, before no compute pass at a present ([the targets broken down again](m6-16l-to-16v.md#the-steps)):

| Old | New |
|---|---|
| 16t, 16u | 16u, 16v |
| 16v, 16w, 16x | 16w, 16x, 16y |

The overview `m6-16l-to-16u.md` became `m6-16l-to-16v.md`. Records between commit 5f2cc43 and this change that name 16t to 16x mean the steps one letter later.

## Numbers before 17a's insertion

On 2026-11-16, after 16v and with 16w to 16y waiting for their hosts, the picture's detail and the `gl` backend, 17a to 17d, were put before the town's identity and marks ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 17a, 17b | 17e, 17f |

Records before this change that name 17a and 17b mean the town's identity and marks and the town against Dolphin.

## Numbers before 17c's insertion

On 2026-11-17, after 17b, a step found in 17b's measure, a pack's replacement handed over before its made levels, was put after 17b as 17c, before bloom, ambient occlusion and presets ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 17c, 17d | 17d, 17e |
| 17e, 17f | 17f, 17g |

Records between commit 3e00b37 and this change that name 17c to 17f mean the steps one letter later.

## Numbers before 17e's insertion

On 2026-11-17, after 17d, the occlusion by its horizons and a faint bloom, which the developer asked for on looking at 17d's, was put after 17d as 17e. The `gl` backend, which the developer held until later, went after the town against Dolphin ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 17e | 17h |

17f and 17g keep their numbers. Records between commit 36d93ef and this change that name 17e mean the `gl` backend.

## Numbers before 17f's insertion

On 2026-11-17, after 17e, the 2D at the window's own edges, which the developer asked for in place of the safe area, was put after 17e as 17f, before the town's steps ([roadmap.md](../roadmap.md#steps), Order):

| Old | New |
|---|---|
| 17f, 17g | 17g, 17h |
| 17h | 17i |

Records between commit 890967a and this change that name 17f to 17h mean the steps one letter later.

## Numbers before 17h's insertion

On 2026-11-17, after 17f and before 17g was built, the scene's classes, dynamic lighting, shadows and reflections, and ray tracing, which the developer asked for soon after the town's identity, were put after 17g as 17h to 17m ([their overview](m6-17h-to-17m.md)):

| Old | New |
|---|---|
| 17h | 17n |
| 17i | 17o |

17g keeps its number. Records between commit d571d03 and this change that name 17h and 17i mean the town against Dolphin and the `gl` backend.
