# Step specs

A milestone with a step table is built one step at a time ([roadmap.md](../roadmap.md), How a step is built), and each step's spec is a file here, named by its milestone and step: `m6-9c2.md` is M6's step 9c2. A step's row in the roadmap's table is part of its spec, and links to its file. A spec is written before its step starts, in a document change of its own, and a gap its build finds is settled in the file.

A built step's spec stays as it was built. It says what the step was to do and prove, not what the library does today: that is in the other documents, which each step changes in its own commit.

Each spec is the whole of its step ([How a step is built](../roadmap.md#how-a-step-is-built)). "As emu64 does" names the function of that name in the decompilation's `src/static/libforest/emu64/emu64.c` (`seg2k0` is in `emu64_utility.c` beside it), on ac-decomp-sonar's `port` branch, which the step follows as its source reads; a test's expected values are worked out by hand from that source, never taken from a run of the code under test. Paths are sonarlib's unless they say otherwise.

## M6: first port, Animal Crossing

The steps' rows, which say what each step proves and which are built, are in the table of steps in [roadmap.md](../roadmap.md#steps). An overview covers a group of steps: why the step was split, and what was found and decided for all of them. This list is in the order the steps are built, as that table is. A step it does not list is not specified yet: that table has its row, and its group's overview, if it has one, has what is decided for it so far.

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
| 9a to 9f | [Presentation](m6-9a-to-9f.md), the overview |
| 9a | [A frame's time at its submit, and measured runs at a display's rate](m6-9a.md) |
| 9b | [Animal Crossing's identity and marks](m6-9b.md) |
| 11a to 11d | [Playing and saving](m6-11a-to-11d.md), the overview |
| 11a | [The player's platform](m6-11a.md) |
| 11b | [Card files in the console's bytes](m6-11b.md) |
| 11c | [Animal Crossing's saves](m6-11c.md) |
| 11d | [Moving saves between the port and Dolphin](m6-11d.md) |
| 9f0 | [The port's known faults](m6-9f0.md) |
| 9f1 | [Replay scripts and the town replay](m6-9f1.md) |
| 9f2a | [Deterministic windows](m6-9f2a.md) |
| 9f2b | [Recording live input](m6-9f2b.md) |
| 9f2c | [Saves in replays](m6-9f2c.md) |
| 9f3a | [Interpolation off](m6-9f3a.md) |
| 9f3b | [State hashes and dumps](m6-9f3b.md) |
| 9c1 | [The window followed](m6-9c1.md) |
| 9c2 | [The 3D views widened](m6-9c2.md) |
| 9c3 | [The culling hook](m6-9c3.md) |
| 9d1 | [The 2D's place and scale](m6-9d1.md) |
| 9d2 | [The 2D marked](m6-9d2.md) |
| 9e1 | [The picture's settings and supersampling](m6-9e1.md) |
| 9e2 | [Samples at runtime](m6-9e2.md) |
| 12a | [Specialized shaders](m6-12a.md) |
| 10a to 10e | [The port's build links no GX front end](m6-10a-to-10e.md), the overview |
| 10a | [The reference's own program](m6-10a.md) |
| 10b | [`m_play`'s copies through the emu64 kit](m6-10b.md) |
| 10c | [J2D through `kits/jsys`](m6-10c.md) |
| 10b2 | [A dropped frame's copies](m6-10b2.md) |
| 10d | [`JUTResFont` through `kits/jsys`](m6-10d.md) |
| 9f3c | [Data that looks like a pointer](m6-9f3c.md) |
| 10e | [The frame without the front end](m6-10e.md) |
| 12b | [Specialized pipelines in the pipeline list](m6-12b.md) |
| 9e3 | [Dynamic resolution](m6-9e3.md) |
| 9f4a | [The town replay extended](m6-9f4a.md) |
| 13a to 13g | [The native renderer](m6-13a-to-13g.md), the overview |
| 13a | [Follow mode exact](m6-13a.md) |
