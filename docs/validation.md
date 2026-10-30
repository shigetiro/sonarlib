# Validation

sonarlib must show that it renders and sounds like the original before ports can rely on it, and ports must show that they behave like the original. Every claim of fidelity in these documents is checked by a test listed here.

## Test tiers

| Tier | What it needs | Where it runs |
|---|---|---|
| Unit | Nothing | CI, every platform |
| Synthetic | Generated test scenes and sounds, no game data | CI, every platform and backend, headless |
| Corpus | FIFO logs and audio captures from games the developer owns | Local and private CI only. Game data is never committed. |
| Port | An imported game | The port's own CI or local runs |

A test target registered with a tier that is not actually run fails the build. This keeps "test exists" from being mistaken for "test passes".

## The FIFO-log oracle

Dolphin can record a game's GPU command stream to a FIFO log (`.dff`). The log holds:

- the GPU register state at the start;
- each frame's command bytes;
- the memory the GPU read: textures, vertex arrays, display lists.

Dolphin can replay a log through its software renderer, which models the hardware closely.

sonarlib's oracle test:

1. reads a `.dff` with a clean-room reader in `formats/gx`;
2. feeds it to the GX front end, which builds native frames;
3. renders them at 1x with every enhancement off;
4. compares each frame with Dolphin's software-renderer output for the same log.

The oracle checks combiner math, blending, fog, indirect texturing, copies and depth behavior against real game content. It needs no port of the game, so sonarlib's rendering is validated before any port boots. Dolphin's own FifoCI uses the same pattern to catch regressions.

Comparison metrics, per frame:

- the share of pixels that differ;
- the largest channel difference;
- a perceptual difference score.

Thresholds are set per tier: near-exact for combiner math, looser for rasterization edges, which differ slightly between GPUs.

The oracle does not cover interpolation, widescreen, or anything the game decides on the CPU. Those are covered by the tests below.

## Synthetic scenes

`tests/scenes` holds programs that draw targeted cases through the native API and the GX front end:

- every combiner input and operation;
- each texture format and palette mode;
- each fog type;
- indirect texturing modes;
- copy formats and depth reinterpretation;
- alpha test with each depth timing;
- wide lines and points.

Their goldens come from Dolphin's software renderer, by playing the same scenes as a recorded FIFO log, or from a reference rendering checked once by hand. They run in public CI on every backend.

## Port goldens

A port records an input replay from boot, then captures frames at chosen ticks:

- with enhancements off;
- at 1x;
- through a virtual display (rendering offscreen at a fixed size, with no window);
- with the null audio sink.

The reference is Dolphin running the same input movie, dumping the same ticks. Port goldens check the whole chain: game code, kits, loading, and rendering.

## Frame-rate sweep

For any scene, from synthetic tests up to a port's replay, the sweep runs the same input sequence at presentation rates of:

- 30, 60, 90, 120, 144, 240 and 360 Hz;
- uncapped;
- with interpolation off.

Requirements:

1. **Simulation state is identical at every rate.** Game state hashes per tick, or the port's own state dump, must match.
2. **At alpha = 1 the presented frame is bit-identical** to the frame rendered without interpolation.
3. **Presented frames are monotonic.** No tagged transform moves backward in time between consecutive presented frames, except at recorded snaps.
4. **Every snap has a recorded cause**: cut, teleport, no match, threshold, or rate change.

## Determinism

A port that claims Exact-tier simulation runs a determinism test. It replays scripted input and compares per-tick game state with a trace from Dolphin: positions, RNG state, and key variables chosen per game. A trace is read through Dolphin's debugger interface at the same ticks. The first differing tick and variable are reported, which makes floating-point and timing differences quick to find.

## Audio

| Test | Reference |
|---|---|
| ADPCM decoding | Bit-exact against known decoder output |
| Voice resampling, ramps, loops | Exact-tier output against Dolphin's low-level DSP emulation, for synthetic voice scripts |
| Effects (reverb, chorus, delay) | Against Dolphin's low-level DSP emulation, with spectral and envelope tolerances |
| Port audio | The null-sink render of a replay compared with Dolphin's audio dump of the same movie, aligned by tick |

## Performance budgets

Budgets are checked in CI on a reference machine profile. They fail the build when exceeded.

| Budget | Target |
|---|---|
| Presented frame, CPU (transform blend, encode, submit) | Under 1.5 ms for 5,000 draws |
| Frame recording and render-list preparation per tick | Under 2 ms for 5,000 draws |
| Heap allocations per presented frame | Zero, checked by an allocation-counting hook |
| Ubershader fallbacks after warm-up in a port replay | Zero for baked content |
| Pipeline compiles that block a frame | Zero |
| Audio callback | Under 25% of its period |

## Seam audit

[porting-model.md](porting-model.md) defines the seam audit. It runs as a test in each port, so a rise in seam counts fails CI exactly like a failing frame.

## Captures

`tools/capture` drives Dolphin for the corpus and port references:

- record FIFO logs;
- play input movies;
- dump frames and audio at given ticks;
- read memory traces through the debugger interface.

It runs headless. Its outputs are stored under the developer's private corpus directory, with a manifest of which game version and settings produced them.
