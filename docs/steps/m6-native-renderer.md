# M6's native renderer steps

An overview of M6's native renderer steps: 16a to 16c and 16w to 16y. Their rows are in the table of steps in [roadmap.md](../roadmap.md#steps). Each step gets a spec of its own beside this one, written in a document change of its own before the step starts.

The town ran no better on the player's build at 15b than it had through the GX front end, and stretching the window cost the GPU far more than the added pixels explain. An audit of the GPU sink at `39ef5ad` found two causes, and both are the library's:

- **A followed window draws past its size.** The target jumps a whole render scale at a time.
- **The GPU still interprets every classic material.** One general shader runs GX's TEV and lighting units for every pixel and vertex, from the material's words read out of a buffer ([rendering.md](../rendering.md), Shaders).

The second cause is the per-pixel half of a translation layer, the half that D43 was meant to leave behind ([decisions.md](../decisions.md)). A kit compiles its middleware's geometry once, but the GPU still runs an interpreter. 13's specialized shaders let the driver fold that interpreter's words, but its code stays, and only on SPIR-V.

These six steps replace it, and the general shader, 13's specialization and their setting are deleted:

- core compiles each material into shaders written for that material alone, from a generic material IR;
- the GPU runs no interpreter;
- a window's size costs only the pixels it shows.

Until 2026-11-13 the group had a seventh step, 16g: sampling, early depth and the first clear. They moved to [the frame's cost](m6-16d-to-16h.md), a group built between 16c and 16w, whose 16g takes the sampling and early depth and whose 16f takes the first clear. On 2026-11-14 this group's last three steps, 16i to 16k, became 16l to 16n, after [the targets broken down](m6-16i-to-16k.md), and on 2026-11-15 they became 16o to 16q, after [the targets broken down again](m6-16l-to-16v.md), then moved on a letter with each step put in that group, to 16w to 16y ([Step specs](README.md#numbers-before-16ls-insertion)).

Every port draws through the renderer this builds: GameCube kits now, and Switch games in M10, whose shaders a separate tool translates into the same IR on the player's machine ([decisions.md](../decisions.md) R9).

## What was found

- **A followed window's target is the next whole scale's.**
  - **The rule:** with the render scale at 0, `GpuSink::follow` (`src/core/render/gpu_sink.cpp:4258`) takes the smallest whole scale whose rows cover the window's box (`window_scale`, `src/core/render/place.hpp:53`). The target is then the logical display at that scale.
  - **At 1920 x 1080:** the box is 1920 x 1079. The target is 2562 x 1440, 3.69 million pixels drawn for the 2.07 million shown, then filtered down by the present.
  - **One row past a whole scale takes the next one.** A 1280 x 959 window draws 1280 x 960, but a 1282 x 961 window draws 1920 x 1440: 2.25 times the pixels for two more rows and columns of window. That is what a stretched window shows: the GPU's time rises in steps, out of proportion to the size.
  - **At a fixed render scale the window is not the cause:** the target stays the same at any window size, and only the present's draw into the window grows with the window.
- **Classic materials are interpreted per pixel.** `shaders/mesh_combiner.frag.hlsl` has 669 lines and runs up to sixteen TEV stages for every pixel, from the draw's fragment block in the records buffer:
  - it reads the stage count, the inputs, the swap tables, the stages' words, the alpha test, the fog and the indirect lookups from that block, row by row;
  - it does the integer math as Dolphin's PixelShaderGen writes it;
  - it samples eight textures, each with `SampleGrad` at coordinates in 128ths of a texel;
  - it then applies the alpha test, the fog, the RGBA6 dither and quantization, the z texture, the constant alpha and discard.

  It is built as twelve modules: base, early and depth, each with and without motion vectors and multisampling.
- **And per vertex.** `shaders/mesh.hlsli` interprets GX's texgens, emboss included (`generate`), and its two lighting channels (`channel_color`, `light_scale`), from the draw's generate and light blocks, for every vertex.
  - It passes eight texture coordinates and two colors whatever the material uses.
  - About fifty vertex shaders include it: mesh, color, uv and combiner, each for points, skinning and blending, with and without motion vectors.
- **13 folds words, not code.**
  - **What it is:** a specialized shader is the general shader's module with its 76 specialization constants set to one material's words. The driver folds what those words decide, but the program stays the interpreter's: its stage loop, its selects over every input a stage could name, and the block's whole layout.
  - **Where it applies:** SPIR-V alone. Metal and D3D12 would run the general shader for every pixel.
  - **The vertex side** is not specialized at all.

## What was measured

The harness ran the port for 1300 ticks with no input, which plays the title's demo, in a virtual window of 2560 x 1440 on an RTX 3090, with the frame limit off and pacing immediate. Each figure is the median frame time of the steady frames after tick 700, in microseconds, at render scales 1, 2, 3 and 5. The harness's scripts are the agent's own and are not in the repository.

The variants:

- **A0** is the port as built.
- **A1** is the same build with the combiner's fragment shader cut to its first texture times its color.
- **A2** cuts it to the color alone.

A1 and A2 draw wrong pictures. They bound what the interpretation costs, not what a native shader will cost.

| Variant | 854 x 480, 0.41 Mpx | 1708 x 960, 1.64 Mpx | 2562 x 1440, 3.69 Mpx | 4270 x 2400, 10.25 Mpx | Per Mpx, 1x to 5x |
|---|---|---|---|---|---|
| A0, as built | 146 | 197 | 289 | 554 | 41 µs |
| A1, texture times color | 121 | 147 | 190 | 428 | 31 µs |
| A2, color | 109 | 130 | 182 | 337 | 23 µs |

- **The fragment interpretation is the largest cost measured.** At 3x, A1's frame is a third shorter than A0's, and A0's pixels cost 41 µs a million where A1's cost 31.
- **The vertex interpretation and SampleGrad each cost between nothing measurable and a fifth of the frame.** Two more variants were measured, in two interleaved rounds whose runs vary by about 20%:
  - A4, with the vertex shaders' texgens and lights cut, ran 521 to 526 µs at 5x, against 544 to 571 µs for the same build unchanged.
  - A5, with implicit-derivative sampling in place of `SampleGrad`, saved 0 to 20% at 3x.
- **What does not scale with pixels** is about 120 to 146 µs a frame at 1x.
- **The window's present,** drawing the target into the window, costs about 4.6 µs per million window pixels.
- **One variant measured nothing.** A6 removed discard, which changed what is drawn, and ran 3.6 to 5 times slower. It says nothing about early depth, which is measured on the native shaders (16g, [the frame's cost](m6-16d-to-16h.md)).

**The player's window, after 16a, by the GPU's own clock.** A frame time holds the CPU's and the driver's waits as well as the GPU's work, so the player's window was measured a second way: a Vulkan layer of the agent's wrote a GPU timestamp at the start and the end of every command buffer the port submitted. The run was the title's demo in a virtual 2560 x 1369 window, with pacing `limiter` at 120 fps for 3000 ticks, measured from 40% to 95% of the run.

- **A frame's own work:** a main pass of about 156 µs, the present's of about 27 µs, and two submits of a few small copies each, about 2.2% of the GPU at the clocks the desktop held (P0, 1935 MHz).
- **Where the main pass goes:** with every draw skipped, it takes about 20 to 40 µs at that size, so its draws take about 115 to 135 µs of it. About 55 µs of that is the interpretation, which 16c replaces, and about 70 the draws with no texture and no combiner ([16c's spec](m6-16c.md), the breakdown).
- **NVIDIA's utilization counter does not show it as a share.** `nvidia-smi`'s figure is the whole GPU's, every program's included, and the desktop's own part of it moves from hour to hour: 48% at one reading, 72% at another.
  - **Interleaved** with idle runs of 20 seconds, the port at the cap raised it from 72% to 76%.
  - **A synthetic load raised it the same:** a buffer fill whose GPU time, measured the same way, was 2.2%, in the port's five submits a frame.
  - **120 frames a second of empty submits** alone raised it about 1.5 points.
  - **`pmon`'s figure for the port** read 12% to 23% across runs of one build, and showed the port in only 13 to 21 of 60 samples.
- **The first clear:** in the title's demo, the first view drawn clears the whole main target, drawn as a triangle over every pixel. Made instead as the pass's load op, in an unbuilt prototype, the main pass took about 150 µs, 6 µs less (16f, [the frame's cost](m6-16d-to-16h.md)).
- **Not measured:** a real window's swapchain and the compositor's draw of the window, which the harness cannot open.

**The variants by the GPU's own clock.** 16c's spec timed the port's measured runs, headless at 640 x 480 a scale, with its timestamp tool: A0 costs 35.7 µs a million pixels, A1 19.2 and A2 18.7, with 32.0 to 37.1 µs fixed in each. So the interpretation is about half of the GPU's time a pixel, and none of the fixed cost; the frame times above hold the CPU's and the sync's waits too.

## What is decided for all six

- **Materials are compiled, not interpreted** ([decisions.md](../decisions.md) D47).
  - **When:** core keeps each classic material's record when the material is made, and turns it into a vertex shader and a fragment shader of its own when its first pipeline of each kind is made, on the pipeline's worker: a shader depends on the pipeline's vertex inputs and variant as well as the material ([16c's spec](m6-16c.md)).
  - **What becomes code:** the material's stages, inputs, swap tables, alpha test, fog, indirect lookups, texgens and lighting become straight-line code over constants. Each shader reads, passes and samples only what the material uses.
  - **What stays a draw's value**, read from its records row: whatever a game animates. That is the registers, the konst colors, the alpha test's references, the alpha cutoff's value, the constant alpha and its pass bit, the dither's parity, the swizzles, the fog's values, the level biases, the depth bias, the matrices, the lights and their presence, the eye and view rows and the sizes, so animating a value never makes a shader.
  - **TEV's and GX lighting's semantics stay the definition** (D10), and the oracle and the tests check them. The GPU runs no interpreter of them.
- **A material IR,** generic, typed and in SSA form, with nothing of GX in it.
  - **It holds:**
    - inputs: vertex attributes, varyings, the vertex index, the fragment's coordinates and constants;
    - fetches: a draw's values read from its records row in a storage buffer at a word index, and uniform rows;
    - arithmetic, integer and bit operations, compares and selects, conversions, composites and matrices, and the math functions today's shaders call;
    - texture samples: implicit, with a bias, with gradients and at a level;
    - derivatives, discard, early fragment tests and outputs;
    - an exact flag on the float operations a driver may fuse.

    16b's spec lists the operations ([m6-16b.md](m6-16b.md)).
  - **Branch-free at first,** since classic materials need no branches. Structured control flow, loops and the rest of a programmable shader's needs come with M10's programmable materials, whose Maxwell shaders M10's separate tool translates into the same IR ([roadmap.md](../roadmap.md), M10; [decisions.md](../decisions.md) R9).
  - **Lowering is core's**, as compiling a model is (D43). A kit makes materials as it does today and knows nothing of shaders.
- **Writers, no compiler.**
  - **SPIR-V:** the IR's module writes it from the IR directly, as Switch emulators write theirs from their own IRs, so no shader compiler ships (D11).
    - The opcodes and enums come from KhronosGroup's SPIRV-Headers, fetched from its official upstream at configure for every shader build.
    - The tests validate every module they write with `spirv-val`: the host's, or one built from the pinned SPIRV-Tools. It is required whenever tests build, and the library links none of SPIRV-Tools.
  - **Metal takes MSL.** SPIRV-Cross's MSL backend, already the build's for its offline shaders and taken from its official upstream, turns the written SPIR-V into MSL at runtime on Apple's platforms. The tests run it on Linux.
  - **D3D12 takes DXIL,** which needs a writer researched in a step of its own (16x).
  - **Until 16x:** SDL_GPU picks Vulkan before D3D12 where both are available, so Windows draws natively from 16c. Until 16w and 16x are built, a Metal device and a device that takes only DXIL keep the general shader, and no other device does.
- **No interpreter left.**
  - **What is deleted** once the writers cover every backend:
    - the general shader and 13's constants and their tables;
    - `sonar.video.specialized_shaders` and `sl_render_set_specialized_shaders`;
    - the specialized counts in `sl_render_stats`;
    - the pipeline list's specialization table's name and 13's meaning of it: its records stay, as the native shaders' own (16c's spec);
    - the words "ubershader", "bake" and "specialized shader" in the documents.
  - **What happens to a pipeline still compiling:** with nothing to fall back to, the present waits for it. To keep that rare:
    - a material's shaders are written at its first pipeline's make, on the pipeline's worker, in microseconds against the driver's compile;
    - pipelines are made on workers from the submit that first draws with them;
    - the pipeline list keeps them from run to run, and a start makes them before the first frame needs them, as 15a's list does.
  - **Waits are counted,** with their time, so a stall is measured and never hidden. The budget is zero waits after warm-up in a port replay, and a first run's waits are published ([validation.md](../validation.md), Performance budgets).
- **Exact.**
  - **The comparison:** a native shader draws its material's pixels byte for byte as the general shader does, on every synthetic scene, golden and frame the tests draw. The general shader is the oracle until 16y deletes it, and Dolphin's goldens remain after it.
  - **The integer math** is exact on any GPU.
  - **The float paths** (lighting, fog and texgens) can differ where a driver fuses a multiply and an add one way in one shader and another way in the other. 16c's spec settles it: every float operation a driver may fuse is marked NoContraction in both shaders, `precise` in the HLSL, and a probe on NVIDIA's driver and lavapipe checks that the marks hold. lavapipe fuses a matrix product and NVIDIA a `dot` even when they are marked, so neither shader writes either: a dot is its marked multiplies and adds, left to right, and a matrix product one such dot a component.
- **Sizes cost only their pixels.**
  - **At a fixed render scale,** a window's size changes the GPU's time only by the present's draw into the window.
  - **Followed,** the target is the window's box, so the GPU's time follows the pixels the window shows (16a).
- **No new switch.** The native shaders are the renderer, not an enhancement, and they draw the original's pixels. `sonar.video.specialized_shaders` goes with the code it switched, since there is nothing left to switch to. Follow mode's exact target draws the pixels shown, and a fixed render scale stays the way to ask for another size.
- **No shader bake.** A material's shaders take the writer microseconds. What a first run waits for is the driver's compile, which a bake cannot do ahead for another machine's driver. So nothing is baked at import, and the pipeline list keeps the driver's work from run to run. The bake that D11 and D38 planned is dropped from the documents.

## The targets

Each is measured with the same harness on the same host, the reference host for these targets, and published in the step's done mark beside the figures of the step before. The tool is in sonarlib's tree from 16c, `tools/gpu_timestamps/` ([16c's spec](m6-16c.md)). Its standard run is a grid: 1280 x 720, 2560 x 1369 and 3840 x 2160, capped at 60, 120, 240, 500 and 1000 fps, and uncapped for the CPU and the sync only. Every done mark from 16c publishes GPU µs a frame at each size and the shares at 120 and 1000 fps beside the step before's, the grid measured after 16a the first baseline. The per-pixel figure and the fixed cost come from the port's measured runs at render scales 1, 3 and 5 (`--measure --render-scale`), whose baseline 16c retakes.

The targets:

- **Per pixel:** the title demo's GPU time per million pixels, from 1x to 5x in the port's measured runs by the GPU's timestamps, falls from 36.0 µs after 16a to at most 31.6 µs, toward A1's 19.2 ([16c's spec](m6-16c.md), the measured runs).
  - If it misses, nothing more of the group is built until what costs is looked into and written down, in a change of its own.
  - 16c's native shaders gave 35.2 µs, missing it ([16c's spec](m6-16c.md), Proof, The measure).
  - The change that looked is [the frame's cost](m6-16d-to-16h.md)'s overview. Most of a frame's cost was found outside the shaders' work a pixel, and what remains of that work goes to its 16f and 16g, built before 16w.
- **Fixed cost:** the GPU time that does not scale with pixels, 32.2 µs after 16a, is not the interpretation's, since A1 and A2 leave it at 36.5 to 37.1 µs. It does not rise above 38 µs. It was 24.2 µs after 16c.
- **The window:** a followed 1920 x 1080 window draws 1920 x 1079, 2.07 million pixels, where it draws 3.69 million today (16a).
- **Waits:** no pipeline waits after warm-up in a port replay (16y).
- **The player's window:** at 2560 x 1369 and 120 fps, the port's own share of the GPU is at most 5% on the reference host. The share is the GPU time of the port's command buffers over the run's time, from the timestamps above, published with the clocks the GPU ran at. It was about 2.2% after 16a, at P0, and 2.03% after 16c, at P2.
  - Each step's done mark publishes it, and no step may raise it.
  - What the frame holds at that size is broken down in 16c's spec: about 27 µs of present, 24 of the main pass without draws, 70 of draws without shading and 55 of interpretation, 173 µs in all.
  - The share is read from the tool's grid at 2560 x 1369 and 120 fps.

## The steps

They are built in this order: 16a to 16c, then [the frame's cost](m6-16d-to-16h.md)'s 16d to 16h and [its targets broken down](m6-16i-to-16k.md), 16i to 16k, and [again](m6-16l-to-16v.md), 16l to 16v, all before 17a and 17b. 16w to 16y wait for their hosts, a Mac and a Windows host, while the steps after them are built ([roadmap.md](../roadmap.md#steps), Order). The GPU's cost is what a player of the port feels first, and the replay and the goldens that 17a and 17b add are measured on the renderer the port keeps.

**16a: follow mode exact** ([its spec](m6-16a.md)).

- **Does:** with the render scale at 0, a followed window's target is the window's box, and with supersampling a whole multiple of it. Copies, dynamic resolution and the present go through 15b's mapping.
- **Proof:**
  - hand-worked targets for the sizes above;
  - the box byte for byte the target at 1:1;
  - every whole-scale path unchanged;
  - the harness before and after.

**16b: the IR and its SPIR-V writer** ([its spec](m6-16b.md)), built. Its spec corrected this entry's IR, writer and spirv-val (its Gaps in the overview, settled).

- **Does:**
  - the IR as a library module beside the device layer;
  - its validation;
  - the SPIR-V writer;
  - SPIRV-Headers fetched;
  - `spirv-val` in the tests.
- **Proof:** hand-written IR programs, for every operation the IR has, are written, validated and drawn on lavapipe and NVIDIA, their pixels against values worked by hand.

**16c: classic materials native on SPIR-V** ([its spec](m6-16c.md)), built. Its spec corrected this entry's when the shaders are written, the record, Metal and what stays a draw's (its Gaps in the overview, settled). Its measure: 35.2 µs a million pixels, missing the target below, 24.2 µs fixed, and 2.03% of the GPU in the player's window ([its spec](m6-16c.md), Proof, The measure).

- **Does:**
  - the lowering of a classic material, both sides:
    - the fragment side: the combiner, the indirect lookups, the alpha test, the fog, the dither and RGBA6, the write, the z texture, the constant alpha and the cutoff;
    - the vertex side: the texgens and lighting unrolled, only the used varyings passed, the particle combiner's vertex shader too;
  - the sink drawing classic materials by their own shaders on every SPIR-V device, through 13's slots and workers, whose record gains the texgens and channels (the pipeline list's version 11);
  - pipelines keyed by the material's shaders, deduplicated by their bytes;
  - the float operations a driver may fuse marked in both shaders, in a commit of its own;
  - the timestamp tool in sonarlib's tree, its grid the baseline.
- **Proof:**
  - every synthetic scene, golden and the port's goldens, byte for byte as the general shader draws them;
  - the harness against the per-pixel target.

**16d to 16h: [the frame's cost](m6-16d-to-16h.md),** a group of its own. Its 16g was this group's last step: it keeps the sampling and early depth, beside the opaque draws' order, and its 16f takes the first clear.

**16i to 16k: [the targets broken down](m6-16i-to-16k.md),** a group of its own: the CPU's and the GPU's cost at 1000 fps still over the frame's cost's targets after 16h.

**16w: Metal.**

- **Does:** SPIRV-Cross's MSL backend at runtime on Apple's platforms, linked from its official upstream.
- **Proof:**
  - on Linux, every module the scenes draw turned into MSL without error;
  - the pictures on a Mac once one runs the gate. Hosted CI waits until the end, so the step's spec names the host.

**16x: D3D12's DXIL.**

- **First the research,** written down in its own change. The candidates:
  - Mesa's `spirv_to_dxil`, from Mesa's official upstream;
  - a DXIL writer of core's own.

  DXC at runtime is not a candidate, since it ships a compiler (D11).
- **Then the build,** proved on a Windows host that the spec names.

**16y: no fallback.**

- **Does:**
  - the present's waits for pipelines, counted with their time;
  - the general shader, 13's constants and tables, the setting, the call, the counts and the list's table deleted;
  - the documents cleaned of them.

  Its spec checks how a settings file that still holds the removed key is read.
- **Proof:**
  - the port's replay with no waits after warm-up, a first run's waits published;
  - every golden unchanged.

## Leaves out

- **The `gl` backend,** which is not built. When it is, it takes GLSL from the same SPIR-V through SPIRV-Cross, as Metal takes MSL. Its limits on storage buffers are rendering.md's.
- **Copy targets at a scale between whole numbers:** 16a keeps them at the covering whole scale, as 15b does. They are a later step if a port's copies measure.
- **Programmable materials and the IR's control flow,** which are M10's.
- **Merging and batching changes:** the draws stay as 7c to 7h made them.
- **The frame's submits:** a frame submits the tick's small copies apart from its main pass and its present. The GPU idles between them, so merging them changes none of the GPU time measured here. It is a later step if a host's CPU time measures it.
