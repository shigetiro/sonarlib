# Validation

sonarlib must show that it renders and sounds like the original before ports can rely on it, and ports that claim the Exact tier must show that they behave like the original. Every claim of fidelity in these documents is checked by a test listed here.

## Test tiers

| Tier | What it needs | Where it runs |
|---|---|---|
| Unit | Nothing | CI, every platform |
| Synthetic | Generated test scenes and sounds, no game data | CI, every platform and backend, headless |
| GPU | A GPU the `sdlgpu` backend can use. The present test also needs a Vulkan driver with headless surfaces, such as lavapipe. | Local runs, and a Linux CI job on lavapipe. Not in the default tiers. |
| Corpus | FIFO logs and audio captures from games the developer owns | Local and private CI only. Game data is never committed. |
| Port | The developer's own copy of the game, built and imported as a player would ([porting-model.md](porting-model.md)) | Private CI and local runs only. Public CI runs the Unit, Synthetic and GPU tiers. |

Each test is registered with a tier. A build does not build the tests of tiers it does not run, and its configure log lists them. `check-tests` runs the rest and fails unless every one of them ran and passed. This keeps "test exists" from being mistaken for "test passes".

The GPU tier's tests never skip. On a host without a GPU they fail, so the tier stays out of the default list (`SONAR_TEST_TIERS` is `unit;synthetic`). The `gpu` preset adds it: `cmake --preset gpu`, `cmake --build --preset gpu`, then `ctest --preset gpu`. `asan-gpu` runs the same tiers under the address and undefined-behavior sanitizers; the only leaks it suppresses are libdbus's, which SDL's video subsystem loads (`tests/lsan.supp`), and the GPU tests keep the Vulkan loader from unloading drivers (`VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING`), since a driver unloaded at exit leaves what it still holds to be reported as leaks without names. The present test's windows use SDL's `offscreen` driver, so none appears on the desktop. That driver needs a Vulkan driver with headless surfaces: on Linux the test runs on lavapipe (Mesa's `vulkan-swrast` or `mesa-vulkan-drivers`) when it is installed, and fails without it, since NVIDIA's driver has none. `SONAR_GPU_TEST_VIDEO_DRIVER` names another driver, such as `wayland`, to watch the windows on the GPU itself. The virtual window test opens no window at all, so it runs on the platform's default driver, or on `offscreen` where lavapipe is installed; it cannot use `dummy`, which SDL's GPU device does not start under.

`gpu_render` draws through the GPU sink at 64 × 64 and reads the pixels back. It covers clears, culling and winding, depth, each blend mode, the alpha cutoff, viewports and scissors, vertex colors, 16-bit indices, ranges, lines and points, textures, blending between ticks, the pipeline list, the render scale, set at init or changed while running, and a wider display: views, draws and copies placed by their anchors, and the aspect ratio's checks; the post chain's checks, which leave the frame's hash alone; motion vectors, from a draw's transform and its view's camera, at each render scale; meshes with joints, against the same vertices drawn rigidly by each joint's transform: at both ticks and halfway, with motion vectors, 120 order-independent draws batched past a push, a lit draw on a turned joint, a generator reading the position, and a stretched view's anchors; a material's depth offset, which decides the depth test between equal depths for rigid, skinned and frame mesh draws; a transform's normal matrix, against the CPU's lighting through it, rigid and skinned, set, blended and in a lit batch of 40, and turning an emboss generator's tangent and binormal; and a multisampled target, whose edges blend while edges on pixel boundaries, copies, the clears after them, the render scale and motion vectors match one sample's, and depth copies read the depths drawn and cleared, and an alpha cutoff's edge blends while the pixels past it keep their alpha. It also checks that the GPU sink's frame hashes equal the null sink's. Most pixels match within 1 per channel, for rounding; an interpolated color is checked within 2, the scaled targets exactly against the 1x pixels, and meshes with joints exactly, but the lit one within 2.

`gpu_window` presents the GPU sink into virtual windows and reads them back: the main target letterboxed into windows of other shapes, windows made before and after the sink, the 2D layer drawn over it at the window's resolution and placed by its anchors on a wider display, the post chain's upscales against their expected edges and flat colors, area for a smaller window and in place of FSR 1, RCAS steepening an edge between greys, SMAA blending a staircase's steps into the same ramps at two scales while a straight edge stays, and only the ultra preset blending a staircase of faint steps, and, with the UI, the overlay.

## The FIFO-log oracle

Dolphin can record a game's GPU command stream to a FIFO log (`.dff`). The log holds:

- the GPU register state at the start;
- each frame's command bytes;
- the memory the GPU read: textures, vertex arrays, display lists.

Dolphin can replay a log through its software renderer, which models the hardware closely.

sonarlib's oracle test:

1. reads a `.dff` with the reader in `formats/gx`, adapted from Dolphin's;
2. feeds it to the GX front end, which builds native frames;
3. renders them at 1x with every enhancement off;
4. compares each frame with Dolphin's software-renderer output for the same log.

The reader (`sonar/gx/dff.h`) follows the layout of Dolphin's `FifoDataFile` and reads any log a version 6 reader can. It reads a log already in memory, without copying it, and checks every range the log names against the log's size. Each frame's command bytes have their display lists inlined, so the display-list decoder reads them. Given callbacks for them, the decoder reads a stream as Dolphin does: it reports CALL_DL commands, rounding their address and size down to 32 bytes, and it skips each opcode GX does not define as one byte. A frame's memory updates are applied, in order, before the command byte each one names. The reader plays a frame that way into main memory the caller holds, wrapping addresses as Dolphin's FIFO player does; a command an update splits decodes once all its bytes have arrived. The reader loads a log's starting registers into the material decoder's register state as Dolphin's FIFO player loads them, writing the BP bank in address order with its masks and skipping the registers that start GPU work.

The front end (`sonar/gx_frontend.h`) keeps the state a stream builds up, BP and XF registers and XF memory's matrices, and records the draws of each frame into native views, meshes and draws. It computes the projection, viewport, scissor and clear values as Dolphin does. Its materials are core's classic materials: blending, culling and the depth test, and the TEV stages, alpha test and fog as a combiner over both lighting channels, lit per vertex on the CPU, and every texture map the stages and their indirect lookups read.

The oracle checks combiner math, blending, fog, indirect texturing, copies and depth behavior against real game content. It needs no port of the game, so sonarlib's rendering is validated before any port boots. Dolphin's own FifoCI uses the same pattern to catch regressions.

Comparison metrics, per frame:

- the share of pixels that differ;
- the largest channel difference;
- a perceptual difference score.

Thresholds are set per tier: near-exact for combiner math, looser for rasterization edges, which differ slightly between GPUs.

The oracle does not cover interpolation, widescreen, or anything the game decides on the CPU. Those are covered by the tests below.

- **Running.** The oracle is `oracle`, in the Corpus tier (`tests/oracle`). `SONAR_CORPUS_DIR` names the developer's corpus. It holds each log as `fifo/<name>.dff`, and the log's reference frames from Dolphin's software renderer, dumped as images, as `fifo/<name>/<frame>.png`, named by frame index from 0. Each log plays from its starting state up to its last reference, on a main target the size of its references. The `corpus` preset adds the tier: `cmake --preset corpus`, `cmake --build --preset corpus`, then `ctest --preset corpus -L corpus` with `SONAR_CORPUS_DIR` set.
- **Tolerance.** Until the perceptual score lands, a frame passes when at most 1% of its pixels differ by more than 8 in any channel. Each compared frame's share and largest difference are printed, so progress shows before frames pass.
- **Failures.** A failing frame writes what was drawn and a picture of the difference to `oracle-frames/<name>/` in the build's test directory.

## Synthetic scenes

`tests/scenes` holds programs that draw targeted cases through the native API and the GX front end:

- every combiner input and operation;
- each texture format and palette mode;
- each fog type;
- indirect texturing modes;
- copy formats and depth reinterpretation;
- alpha test with each depth timing;
- wide lines and points.

Their goldens come from Dolphin's software renderer, by playing the same scenes as a recorded FIFO log, or from a reference rendering checked once by hand. They run in public CI on the GPU tier's lavapipe job, and are meant to run on every backend once there is more than one.

The harness is in place, with the basic fixed-function scenes M2 needs (`tests/scenes/basic_scenes.cpp`). They cover clears in viewports and scissors, winding and culling, depth, every blend mode, vertex colors with each index format and ranges, perspective, lines and points, the alpha cutoff, depth ranges, and blending between ticks. The GX scenes in the list above come with M3. The first, `gx_stream` (`tests/scenes/gx_scenes.cpp`), sets GX up from zeroed registers as a game does and draws through the front end. It covers perspective and orthographic projections, the EFB's viewport, scissor and offset, GX's clockwise front faces, material-register colors, blending and per-vertex matrices. `gx_textures` binds texture maps through the front end: RGB565, I8 and RGB5A3 textures repeated, mirrored and clamped, modulated by vertex colors or replacing them, blended, and a copy at another address that draws as the same texture. `gx_copies` copies the EFB through the front end as RGB565, halved, as intensity and with a clear, and draws each copy from its address. `gx_texture_channels` draws an IA8 texture to an RGBA6 EFB, in 6 bits a channel, under four pairs of combiners, each taking or leaving out the texture's color and alpha, and one reading its alpha as color. `gx_texture_formats` draws the formats those leave out through the front end, I4, IA4, RGBA8 and CMPR, and each palette format under CI4, CI8 and CI14X2, with indices past 255, palettes at their TMEM addresses, and one texture's indices through two palettes. `gx_lines_and_points` draws lines and points through the front end, expanded as Dolphin expands them: lines of 1 to 6 pixels across and down, a strip whose segments widen across or up and down by their slope, points of 1 to 8 pixels, and lines and points carrying a texture through GX's coordinate offsets, by one, by a half and not at all. `gx_lighting` lights vertex normals on the CPU: a hemisphere under a distant light over an ambient color, and a plane under a spotlight's cone. The combiner scenes (`tests/scenes/combiner_scenes.cpp`) draw core's combiner on the GPU sink, each case a flat square whose value is worked out by hand in the scene: `combiner_arithmetic` covers the regular op's rounding, bias, scales and clamps, the 11-bit registers and the wrap to 8 bits, and every comparison; `combiner_konst` every konst selection; `combiner_stages` registers carried between stages, two textures through swap tables, both rasterized colors, absent and unbound textures, sixteen stages and the alpha cutoff; `combiner_alpha_test` every comparison and op of the alpha test, on the output's low 8 bits and with a cutoff; `combiner_fog` every fog function on orthographic and perspective depth, and the range adjustment at the table's edge and center; `combiner_indirect` each indirect matrix, format, bias and wrap, lookups' coordinate scales, offsets added across stages and the bump alpha; `combiner_points` a point list; `combiner_output` the RGBA6 output, with and without the dither, at the ends of 6 bits and after the alpha test; `combiner_constant_alpha` the constant alpha in one pass and two, under the write masks, in 6 bits and with the cutoff reading the combiner's alpha; `combiner_write` each write, inverted in 6 bits, after the cutoff, under the constant alpha and blended; and `combiner_depth` each z texture format and op, the bias and its wrap, early depth with a z texture and with fragments the alpha test discards, and fog on a z texture's depth, early and late, each depth found by probes drawn just nearer and farther. Their goldens must match exactly. The copy scene (`tests/scenes/copy_scenes.cpp`), `copies`, copies the target into textures in every format, halved, filtered with and without the clamps, with gamma, as intensity and from depth, and clears color and depth after a copy; a later view draws each copy, and its golden must match exactly too. The blend scene (`tests/scenes/blend_scenes.cpp`), `blend_equations`, draws a fragment over a target under custom equations covering every factor, both ops and the clamps, and the write masks alone and together, the last still writing depth; each value is worked out in the scene, and its golden must match exactly.

- **Running.** Each scene is a case of `gpu_scenes`, in the GPU tier. A scene draws through the C API into a 160 × 120 main target. The harness reads it back and compares it with `tests/scenes/goldens/<name>.png`. `SONAR_SCENE_BACKEND` picks `sdlgpu` (the default) or `gl`, which is not built yet, so its scenes fail.
- **Render scale.** Some scenes run again at render scale 2 (`SCENE_SCALED`), into a 320 × 240 target, against `<name>_x2.png`: `clear_viewports`, `viewports_and_depth_ranges`, `combiner_fog`, `combiner_output`, `copies`, `gx_copies` and `gx_lines_and_points`. Each was checked against its 1× golden with every pixel doubled. They match but for sloped edges and gradients, which the finer pixels sample elsewhere; the dither, which runs on render pixels as Dolphin's does; and the half and filtered copies, which read the render rows next to each.
- **Tolerance.** A pixel differs when any channel is more than its threshold (2 by default) from the golden. A scene fails when more than its allowed share of pixels differ. Most scenes allow none. The combiner, copy and blend scenes, whose values are worked out by hand, take a threshold of 0. `lines_and_points` allows 3%, `texture_filters` 2%, and `alpha_cutoff`, `texture_modulation` and `gx_lines_and_points` (at both scales) 1%.
- **Failures.** A failing scene writes what it drew and a picture of the difference, with differing pixels in red, to `scenes/<backend>/` in the build's test directory.
- **Goldens.** `SONAR_SCENES_UPDATE=1` writes the goldens instead of comparing. The current goldens were rendered on `sdlgpu` (Vulkan) and checked by eye. Review any new or changed golden before committing it.

## Port goldens

A port records an input replay from boot, then captures frames at chosen ticks:

- with enhancements off;
- at 1x;
- through a virtual display (a window with `SL_WINDOW_VIRTUAL`: rendering offscreen at a fixed size, read back with `sl_window_read_pixels`, with no window on the desktop);
- with the null audio sink.

The reference is Dolphin running the same input movie, dumping the same ticks. Port goldens check the whole chain: game code, kits, loading, and rendering.

**Differential tests.** A kit that compiles its middleware's models ([decisions.md](decisions.md) D43) is checked against the middleware itself before Dolphin. At each golden tick the port records the frame twice, from the same game state: through the kit, and through the original middleware drawing into the GX front end. A test compares the two frames triangle by triangle: positions in clip space, normals in eye space, and colors and texture coordinates after their matrices, each triangle's material by its description and its textures by content, and names the display list and command where they first differ. The front end is used here as a reference only. Passing first means a later mismatch with Dolphin lies in what both share, not in the compiler. Animal Crossing's emu64 is the first ([roadmap.md](roadmap.md) M6).

**Retained models.** Each step of M6's rendering path has its proof ([roadmap.md](roadmap.md), Steps), and its spec names the tests and their cases ([roadmap.md](roadmap.md), Step specs): `gpu_render` reads back skinned meshes against the same vertices drawn rigidly by each joint, at both ticks and blended, batched, lit and with motion vectors, and checks depth offsets and normal matrices against the CPU; `core_render` checks that an instance resolves to the same draws as its sections recorded one by one, matches across ticks in any order, and refuses what it must; `kit_emu64` checks emu64's tiles, texels and texture matrices, its compiler on hand-built lists and its recorder's identities, lighting and frame hash on the null sink, each against emu64's source worked out by hand. Each merging step must leave the frame hash, the port goldens and a GPU readback unchanged, and reports the batches and bindings it saved in `sl_render_stats`.

`core_material_cache` checks core's material cache on the null sink: one material per description, whatever its debug name or the address of its combiner; the parts a description's draws ignore left out, and counted once its counts and flags reach them; release after 30 frames unfound, and a released description made again; and the descriptions the render module refuses, which are not kept.

`kit_emu64` checks the TEV stages emu64's combiner makes from N64 combine modes against values worked out by hand from emu64's GX calls: the state `emu64_init` leaves; the G_SETCOMBINE_TEV form in one cycle and two, its second cycle left out only when both its color and alpha pass the previous stage on; a hand-mapped mode; the general mapping's single stages, lerps and subtractions split over two stages; a fourth stage that a later mode sets only part of; and modes that read TEXEL1, among them emu64's check of the second cycle's alpha even in one cycle. G_SETCOMBINE_NOTEV and a null description are covered too. It checks the render state the same way: the state `emu64_init` leaves; zmode's depth test and write for each render mode and decal mode, and the color and alpha writes it leaves alone outside a decal that tests depth; blend_mode's blends from opaque and from a blend; alpha_compare's two-sided test, with references of 0 and tests that keep every alpha written as off; cullmode's F3DEX2 cull bits, with both culling triangles out; each call setting only its own state; and a null description. It checks the fog emu64 sets from its fog factors and projection against the values the console computes, to their bits: linear fog for perspective and orthographic projections, with a range from real fog factors whose division order shows in the register, and one that wraps as unsigned; GXSetFog's fog without depths, and a B of exactly 1; a scale made infinite and negative by the shift's count, the console's default NaN, and a NaN carried from the matrix; no fog without the blender's fog color, G_FOG or a multiplier; and fog setting only its own fields. It checks emu64's tiles and palettes on the null sink, which shows which content makes which texture: `emu64_init`'s black texture in every tile, clamped and linear; one level a tile, even for sides that halve; point sampling and the wrap modes, 3 repeating; palettes copied when they load, a CI4 tile reading 16 entries, a load past 256 entries keeping 256 and a shorter one keeping the entries past it; texels read again when a tile is set and at each frame, not before; binding by content, and a texture unbound for 30 frames released; textures that run out of memory keeping nothing; and the tiles and palettes it refuses. `fmt_gx_texture_cache` checks the cache the same way: the levels it takes, one texture for each content, release and the samplers it maps. `gpu_gx_textures` draws them on the GPU sink, point sampled, and reads every texel back: each format's native texture against formats/gx's decoder's RGBA8, CMPR's endpoints and the CI formats through each palette format included; each level of a mipmapped texture, held to that level by its LOD range; and the kit's black texture and its CI4, CI8 and RGB5A3 tiles, through a palette loaded in the host's byte order. It checks the materials object against emu64's dirty_check, fill_rectangle and draw_rectangle, with the combiner, render state and fog above as the values they set: the state `emu64_init` leaves, the setters' dirty flags, among them a new blend color reaching the alpha test only when othermode low is next dirtied; the fill color, primitive color and LOD fraction, and environment color in REG0 to REG2; culling, depth and a new cycle type mapping the combine mode again; the lighting channel for G_LIGHTING and G_LIGHTING_POSITIONAL with the lights' count and ambient color; fog from the factors and the projection; what fill and texture rectangles set, in copy mode and out, and what later triangles keep, the stage orders until the combine mode is mapped again and generators past GX's count reading coordinates 7; one material per look across draws, frames and `emu64_init`, and release after 30 frames; and the draws it refuses. The kit's stages, render state, fog, materials and textures have not been drawn against Dolphin yet; the port's goldens cover that.

## Frame-rate sweep

For any scene, from synthetic tests up to a port's replay, the sweep runs the same input sequence at presentation rates of:

- 30, 60, 90, 120, 144, 240 and 360 Hz;
- uncapped;
- with interpolation off.

It also runs each enhancement on and off at one rate, and those runs check requirement 1 only. Draw-and-update mode is the one exception ([rendering.md](rendering.md#distance-and-detail)).

Requirements:

1. **Simulation state is identical at every rate.** Game state hashes per tick, or state dumps ([decisions.md](decisions.md) D31), must match.
2. **At alpha = 1 the presented frame is bit-identical** to the frame rendered without interpolation.
3. **Presented frames are monotonic.** No tagged transform moves backward in time between consecutive presented frames, except at recorded snaps.
4. **Every snap has a recorded cause**: cut, teleport, no match, threshold, scene load, or history gap.

Two synthetic tests run the sweep in deterministic mode, in virtual time:

- `sweep_tick30` runs the tick30 example's scripted input, live and replayed, and checks requirement 1 and that presented images never step back in simulation time. One run of 20 ticks is uncapped, in real time.
- `sweep_scene` checks all four requirements on an animated scene of two views, 13 transforms and a particle set of 5 particles, recorded in a different order every other tick. Over 150 ticks the scene spawns, despawns and teleports objects, marked and unmarked. It also turns one past 90°, forgets an owner and reuses its ids, cuts a camera with and without marking the cut, loads a scene, stops submitting frames for 11 ticks as a load does, and changes the tick rate twice. For each tick's frame it works out which transforms must snap and why, and at each present it checks four things. Each snap must carry its planned cause and nothing else may snap. Snapped values and every value at alpha 1 must be bit-identical to the recorded frame. Other values must be the blend of their two frames; for each particle, the blend of its own two records, as the GPU sink's vertex shader computes it. Nothing may move backward between presents except where it snaps. It also presents at alpha 1 after every submit, so requirement 2 is checked at every rate and not only with interpolation off. One more run of the scene is uncapped, in real time.

## Determinism

A port that claims Exact-tier simulation ([decisions.md](decisions.md) D26) passes two levels of test:

1. **Native determinism.** The same inputs give the same per-tick state on every host, compiler, optimization level and presentation rate.
2. **Parity with the original.** That state matches what the original game computed on its hardware.

Both run in deterministic mode ([platform.md](platform.md)), where every time source the game can observe follows the tick counter. Level 1 is cheap. The library's own determinism tests on synthetic programs run in public CI; port replays need the game, so they run on private runners. Level 2 needs captures from Dolphin and runs on the private corpus. Neither proves the absence of divergence. What a port can claim is "no divergence over N hours of corpus", with N published.

### Native determinism

- **Replay hash matrix.** Each private CI host replays the port's scripted inputs and writes a hash of the game's state per tick. The hashes from Clang, GCC and MSVC, at debug and release, on x86-64 and ARM64, must all agree. A mismatch reports the first differing tick.
- **Frame-rate sweep.** Requirement 1 of the sweep above.
- **State dumps.** When hashes differ, both runs dump the first differing tick ([platform.md](platform.md), State dumps), and `sl-dump-compare` names the first variable that differs. The `dump_tick30` test plants a divergence in the tick30 example and checks that it is reported by the variable's name.
- **Sanitizers.** The replays also run under AddressSanitizer, UndefinedBehaviorSanitizer and, on Clang, MemorySanitizer. Decompiled code can read uninitialized memory or read past an array into the next variable, which the console tolerated and which 64-bit layouts change ([decisions.md](decisions.md) R18).

The state hash covers what the port registers with one call per structure: typically the actor or object pool, the random-number seed, and the game's own clocks. Pointers and padding are excluded.

### Parity with the original

- **Dolphin traces.** `tools/capture` (planned) replays an input movie in Dolphin and reads chosen variables through the debugger interface at chosen ticks: positions, RNG state, and others picked per game. The port replays the same movie and compares. The first differing tick and variable are reported, which makes floating-point and timing differences quick to find.

Input movies replayed in Dolphin are the parity corpus for every port that claims Exact-tier simulation. No game gets a harness of its own. A port that changes gameplay ([decisions.md](decisions.md) D34) keeps native determinism, which is all that replays and online play need, and drops parity for what it changed. Dolphin's interrupt timing is not the port's virtual timing, so a game whose state depends on when interrupts fire can differ at those points. Each such difference is listed and explained.

### Floating-point helpers

The helpers that reproduce the console CPU's floating-point behavior ([porting-model.md](porting-model.md)) have differential tests. Each helper runs over large sets of inputs, including denormals, infinities, NaNs and ties, and its results must equal a reference bit for bit:

- Dolphin's interpreter, for every helper;
- a homebrew test program run on a real GameCube or Wii, where one is available.

## Audio

| Test | Reference |
|---|---|
| ADPCM decoding | Bit-exact against known decoder output |
| Voice resampling, ramps, loops | Exact-tier output against Dolphin's low-level DSP emulation, for synthetic voice scripts |
| A kit's DSP microcode renderer | Values worked out from Dolphin's high-level renderer for that microcode, then a port's audio against Dolphin's dump |
| Effects (reverb, chorus, delay) | Against models of the SDK's effect library, which ran on the CPU, with exact and one-step tolerances |
| Port audio | The null-sink render of a replay compared with Dolphin's audio dump of the same movie, aligned by tick |

`base_adpcm` covers the ADPCM row. FFmpeg's `adpcm_dtk` decoder, an implementation separate from the one sonarlib adapted, provides the expected output for a disc-stream vector. FFmpeg's `adpcm_thp` leaves out the hardware's rounding, so a DSP-ADPCM vector is checked against a model written from the hardware's formula instead. `tests/unit/base/adpcm_reference.py` makes both vectors and prints the expected values.

`core_audio` checks the voice engine against the rules in [audio.md](audio.md), The voice API. Those rules come from Dolphin's high-level model of the AX microcode. The checks cover every source format's reads, loops and ends, the ADPCM loop context and streams against `sl_dsp_adpcm_decode`, 16.16 pitch timing and the interpolation lag, ramps, the low-pass and each clamp, the filters, read-back from the frame callback, and a mix that hashes the same however its frames are stepped. The Wii's biquad matches an integer model of Dolphin's AX filter on clipping noise within three 16-bit steps. JAudio's IIR matches Dolphin's JAudio ucode within three, and JAudio's distortion matches it exactly, clipping included. The steps come from the console rounding each output to 16 bits and feeding it back. The FIR, which Dolphin does not model, matches the plain sum. All three in order match a float model of the chain, and a new source starts every filter over. A fill voice renders exactly what a PCM voice over the same samples renders, in both tiers, with each interpolation and at four pitches. It is asked once a frame when it gives all it is asked for, and again when it gives fewer. When it gives nothing it stops, what it gives is clamped, and calls back into the voices from it return busy. With every voice taken, an acquired voice takes the lowest priority's oldest below its own, and none at or above it. Giving a voice its priority again makes it the newest there. A voice without a priority is never taken. The taken voice's callback finds its handle stale, and the voice is silent from the next frame. Polyphase interpolation matches an integer model of Dolphin's resampler within one 16-bit step, at four pitches from each bank and from a table the caller passes, clamps included; the default table is pinned by hash to Dolphin's free ROM's, apart from its GBA values. In the Liberty tier they check frames of 220 and 221 samples at 44.1 kHz, tones at four pitches and four rates against ideal sines with no lag, a constant passing unchanged, a ramp read one sample per console sample without interpolation, a tone pitched past Nyquist held 50 dB down where linear interpolation aliases it, the ramps' and the low-pass's timing against the Exact tier's, and a mix that hashes the same however its frames are stepped. For the buses, an aux effect gets frame k − 2's sends in frame k, three channels of 160 samples at 32 kHz, and its output joins the main bus exactly 320 samples after the voice sent it. A bus without an effect drops its sends. An effect given mid-run is first called two frames later, and one removed, even from inside itself, stops at once. Stereo adds the surround send to left and right a frame late, and surround subtracts it from left. Dolby Pro Logic II drops it, adds aux B's left and right a frame late, and gives aux A's effect four channels, two returned to the main bus and two to the rears, while aux B's effect is never called. Liberty at 44.1 kHz gives the effects frames of 220 and 221 samples and returns them exactly 441 samples late. For the output resampler they check tones in the band against ideal sines at four rates, the stopband 60 dB down, a constant and equal rates passing unchanged, the same output for any split of the input, and the capture callback at the output rate. Device pacing runs on the null sink's real-time clock: frames come in order on the audio thread, never more than the latency target ahead of what has played, and stop with shutdown. `core_audio_os` runs audio with `os` started. Under device pacing, the frame callback runs in interrupt context before its frame is mixed, and so do the aux effects, with or without a frame callback, and the mix waits while the CPU is held. Shutdown is clean while the interrupt is pending or running. Alarm pacing needs `os` and keeps to host time. In deterministic mode, each fixed point runs exactly the frames due by virtual time, including at the tick where a 44.1 kHz frame ends. That count holds after the game moves its clock from a frame callback. `core_audio_device` plays through the device sink on SDL's dummy audio driver, which takes audio in real time and plays nothing: frames paced by its queue, a rate of the caller's choice, and a driver that does not exist failing without leaving anything open. For the effects, which the SDK ran on the CPU rather than the DSP, so that Dolphin's DSP emulation never sees them, the references are models of the decompiled library. Both reverbs match a double-precision model of their difference equations within one 16-bit step on noise, the standard one on three channels with its pre-delay, the high-quality one on four with each channel's last allpass, and the first sound arrives at each one's comb and pre-delay lag. They decay 27 to 33 dB, against the 30 their time asks, between 200 ms windows at 0.3 and 0.8 s of a 1 s reverb, at 32 and 44.1 kHz. Crosstalk shares left and right as the library rounded it, and the standard reverb and the four-channel one ignore it. The chorus's impulse response is the table's taps at its delay, from the default table or a player's, and its sweep moves the echo as far and in the direction the settings give. The delay's echoes and their feedback are exact on each channel, the fourth with the surround's settings, at 32 and 44.1 kHz, and it runs as an aux effect on a bus, from C as well. Bad settings, a wrong rate and a fifth channel are refused or silenced. These check sonarlib against its reading of the library; no render from the library itself is compared yet. That comparison, and those of voices, the mix and the Dolby Pro Logic II rears with Dolphin's low-level DSP emulation, wait for the first port whose decompilation has its audio modules ([roadmap.md](roadmap.md), M5).

`kit_jaudio` checks the light JAudio microcode's renderer against values worked out by hand from the arithmetic of Dolphin's renderer, which the kit adapts. PCM16 is picked past a ratio of 4 and interpolated through the game's table below it, its history carried across frames, and ends with the rest of the frame silent and the channel done. PCM8 loops. AFC's high-quality blocks carry the decoder's history across blocks and frames, its low-quality codes scale by the header, and both loop and end. The square wave and a pattern, the low-pass and biquad filters, and a constant sample that keeps its reset are covered too. Volume ramps reach their target, or one short where the step rounds, to the heard buffers and the unheard ones, and not to a buffer the microcode lacks. The output volume scales and saturates, an end ramp halves every volume to silence, and samples past ARAM's end are silent. Before setup the kit renders silence. The kit's frames have not been compared with a Dolphin dump of the game yet; the port's audio row covers that.

## Performance budgets

Budgets are meant to be checked in CI on a reference machine profile, failing the build when exceeded: rows that need a port replay on private runners, and synthetic rows in public CI. No CI job runs that profile yet, so today the time budgets fail only a local build configured for it.

The budget tests measure in every build and print their medians, but fail on time only when configured with `SONAR_PERF_BUDGETS=ON`, the reference profile. That needs an optimized build without sanitizers, so a debug or sanitized build cannot enable it. The allocation row needs no reference machine and fails in every build: `core_render` counts the library's own allocations (`sl_mem`) on the null sink while it records, submits and presents after warm-up, though not the system allocator's or the GPU sink's. The ubershader and blocking-compile rows have no test yet. `audio_budget` covers the audio-callback row on the null sink: everything an audio frame runs, timed frame by frame. A full pool of 64 looping DSP-ADPCM voices, each at its own pitch with polyphase interpolation, half low-passed and a quarter through the biquad, sends to every bus. A frame callback gives each voice new parameters every frame, as middleware did, and both aux buses run effects. It runs the Exact tier in surround with the high-quality reverb and the chorus, and in Dolby Pro Logic II with the four-channel reverb, each resampled to 48 kHz, and the Liberty tier at 48 kHz with the reverb and the delay. Each frame's median is held to a quarter of the 5 ms period. `render_budget` covers the two render rows on the null sink, and `gpu_render_budget`, the same test in the gpu tier, on the GPU sink, headless. It runs 5,000 draws in four views, each transform moving and turning, and times recording through submission and the first blended present after each submit. A worker prepares each frame after its submit, and the present waits for it. The test reads `sl_render_stats` around each step to split the costs by thread: the game thread's recording and submit, the worker's preparation (`prepare_ns`) and the present's own work, which leaves out its wait for the worker (`present_wait_ns`). The recording row holds the game thread's time plus the worker's, and the present row the present's own work. It runs them in recorded order and marked order-independent, so batched, each with plain materials and with classic ones whose draws carry their combiner parameters, and holds all four to the budgets. The game's own work, computing the world matrices, stays outside the clock.

Paced runs follow, in order and order-independent. The game thread ticks at 60 Hz on a thread of its own while the test presents at 240 Hz, as a game would, with classic materials. Each prints how many presents and begins waited for the worker, and how long. It holds the runs only to no begin ever waiting, since a begin's slot holds a frame submitted at least two ticks before. Its times are not held to the budgets: every thread sleeps between bursts, and a host that clocks idle cores down runs each burst slower. On a desktop with the powersave governor, recording takes 3 to 4 times as long paced as back to back, and back down to the back-to-back time when the game thread spins between ticks instead of sleeping.

| Budget | Target |
|---|---|
| Presented frame, CPU (transform blend, encode, submit) | Under 1.5 ms for 5,000 draws |
| Frame recording and render-list preparation per tick | Under 2 ms for 5,000 draws |
| Heap allocations per presented frame | Zero, checked by an allocation-counting hook |
| Ubershader fallbacks after warm-up in a port replay | Zero for baked content |
| Pipeline compiles that block a frame | Zero |
| Audio callback | Under 25% of its period |

## Seam audit

[porting-model.md](porting-model.md) defines the seam audit. It runs as a test in each port, so a rise in seam counts fails the port's CI exactly like a failing frame. It reads only source and build files, so it can run in public CI.

## Captures

`tools/capture` is planned, not yet written. It will drive Dolphin for the corpus and port references:

- record FIFO logs;
- play input movies;
- dump frames and audio at given ticks;
- read memory traces through the debugger interface.

It will run headless. Its outputs will be stored under the developer's private corpus directory, with a manifest of which game version and settings produced them.
