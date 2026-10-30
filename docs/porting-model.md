# Porting model

A sonarlib port is a source port. The decompilation's game code compiles natively, unchanged except at declared edit sites, and links against sonarlib instead of the console SDK. It is not a rewrite: the game's behavior comes from the matched decompilation, not from a reimplementation of it.

## Where a port lives

A port is a branch of the decompilation's repository, or of a fork of it, with one added top-level directory:

```
<decomp>/
  src/ include/ config/ ...     the decompilation, as upstream has it
  port/
    CMakeLists.txt              native build: lists game sources, substitutes seam files, links sonarlib
    seam/                       replacement translation units for seam files
    adapter/                    loop hookup, game-specific kit configuration, interpolation hooks
    importer/                   game asset import: reads the user's disc, writes native packages
    tests/                      the game's goldens, sweeps and replays
    seam-policy.toml            the seam audit policy: which files may name which console APIs
```

The matching build keeps working from the same tree. That keeps upstream decompilation fixes mergeable, and lets the matching build check that edits to shared files did not change code generation.

Edits to the decompilation's own files fall into four declared kinds. The seam audit tags and counts each one:

| Kind | Example | Form |
|---|---|---|
| Seam call site | A GX state block in a game file becomes a material created at init | Port file substitutes the whole file, or a guarded block |
| Portability | Widening a `u32` pointer field, a C fallback for inline assembly, byte-swapping on load | Portable code that still compiles to the same match, or a guard |
| Interpolation hook | Marking an object's draw boundary, or snapping on a teleport | A one-line call through a kit macro, which expands to nothing in the matching build |
| Enhancement | Widening a culling frustum for widescreen | Guarded and off by default |

File-level substitution is preferred to `#ifdef` blocks. When most of a file is seam, `port/CMakeLists.txt` compiles `port/seam/foo.cpp` instead of `src/foo.cpp`, and the original file stays untouched.

## The three seams

### 1. Middleware kits

Most console API use in a GameCube game sits inside a middleware library that the decompilation includes as source: JSystem, HSD (sysdolphin), emu64, MusyX, JAudio, or the Nintendo SDK wrappers each engine has. A kit replaces that library's hardware-facing functions and leaves its logic alone.

For example, `kits/j3d` replaces the backend functions of JSystem's 3D library:

- `J3DShape::draw` records a draw.
- `J3DMaterial::load` binds a material created at model load.
- `J3DMtxBuffer` hands over tagged transforms.

`J3DModel`'s animation, hierarchy and calculation code still runs as the decompilation has it.

Middleware versions drift between games. JSystem in Twilight Princess is not identical to JSystem in Pikmin 2. Kits therefore split into two parts:

- **Format-level code.** It converts BMD/BDL blocks, J2D layouts, or HSD object descriptions into native objects. Formats are stable across versions, so this part is shared.
- **Per-game call-site glue.** It lives in the port and adapts to the game's version of the middleware's classes.

### 2. Game seam files

Some games issue console calls directly from game code, outside any middleware. Each such file is either:

- substituted by a port file that calls sonarlib through a kit or the core API; or
- listed in `seam-policy.toml` as a remaining transitional site.

The measured counts in [reference-projects.md](reference-projects.md) set expectations:

| Game | Seam files outside middleware |
|---|---|
| Animal Crossing | A handful |
| Melee | Dozens; about a third of them debug drawing |
| Twilight Princess | Forty to sixty |

### 3. Platform glue

Each game's port also supplies:

- **The loop hookup.** Where a tick begins and ends, and where frames are submitted.
- **Input mapping.** From sonarlib's virtual controller to the game's pad-reading code.
- **Files.** Mounting the imported packages.
- **Saves.** Mapping the game's memory-card code to sonarlib save storage.

These are usually one small file each.

## The transitional GX front end

`formats/gx` contains a GX front end. It accepts GX-shaped calls, or GX command bytes from game-built display lists and FIFO logs, and turns them into native frames:

- state blocks become cached immutable materials;
- immediate vertices become transient meshes;
- copies become copy operations.

The front end exists for two reasons that do not depend on porting policy:

- The Dolphin FIFO-log oracle in [validation.md](validation.md) needs it.
- Game-built display lists need it at runtime.

A port may also link it to compile seam files unchanged while they are being converted. That gives a booting port early, with these rules:

- The front end is a separate library. Core and kits never use it.
- `seam-policy.toml` lists every game file that calls it. The seam audit reports the count and the call sites on every build. A port reaches *seam complete* when the list is empty.
- Interpolation still works for front-end draws through owner tagging (see [time-and-interpolation.md](time-and-interpolation.md)), but it is less precise than explicit identities.

Whether ports may use the front end at all is open question Q1 in [decisions.md](decisions.md).

## 64-bit and endianness

GameCube code assumes 32-bit pointers and big-endian data loaded in place. This is usually the largest single body of port work, larger than graphics.

| Problem | Approach |
|---|---|
| Big-endian assets read in place | The importer converts assets to native layout once, at import time. A schema describes each structure; it comes from DWARF data where the decompilation has it, or from headers. `tools/schema` generates swap-and-widen converters from it. |
| Offsets relocated to pointers in place (`JSUConvertOffsetToPtr`, HSD `.dat` relocation) | Native-layout packages store 64-bit pointers or offsets widened at import. The relocation code becomes a no-op or reads the widened table. |
| `u32` fields that hold pointers | Widen the field in the port. Where a field is part of an on-disc layout, the importer widens the layout. |
| Display lists that hold pointers (N64 `Gfx` words in Animal Crossing) | Widen `Gfx` to hold a full pointer, as libultraship does. |
| `long` is 32-bit on the console | It is 32-bit on Windows LP64 too, but 64-bit on Linux and macOS. Use fixed-width types in edited code; the seam audit flags `long` in edited files. |
| Switch code that assumes LP64 `long` | The inverse problem on Windows. Same fix. |

**32-bit host builds as a transitional step.** A port may build for 32-bit x86 on Linux and Windows to boot before pointer widening is done. Melee's existing native build does this. sonarlib supports 32-bit x86 hosts for that reason. macOS has no 32-bit target, so 64-bit cleanup is still required before a port is complete.

**Not portable: allocating below 4 GB.** A 64-bit process can try to keep allocations under 4 GB. That fails on macOS, which reserves the low 4 GB, and it is fragile elsewhere. sonarlib does not offer it.

## Inline assembly and paired singles

GameCube code uses PowerPC inline assembly and paired-single math, mainly in matrix libraries, fast copies, and hand-tuned decoders. Each block needs a C equivalent. Twilight Princess has about 60 such blocks without a C fallback; Animal Crossing's NES emulator has about 4,400 lines of assembly.

`base` provides `sonar/legacy_math.h`:

- The console matrix and vector operations in C (`MTXConcat` and its relatives), under neutral names.
- Paired-single helpers that reproduce the console's rounding where a port needs exactness: fused multiply-add, and single-precision intermediates.

Ports call these from their C fallbacks. A port may disable a feature whose assembly is not yet converted, such as the NES emulator, and report it as unsupported.

## Floating-point determinism

Gameplay that must match the original to the bit needs the same floating-point results. Examples are Melee replays and any game whose physics drives event triggers. The PowerPC compiler used fused multiply-add where it chose to. Host compilers make different choices.

- Ports compile game code with `-ffp-contract=off` (or the MSVC equivalent) and SSE2 math, never x87.
- Where the original used a fused operation, the C fallback calls `fmaf`.
- [validation.md](validation.md) describes determinism tests that run scripted inputs and compare simulation state against a Dolphin trace.

Determinism is the Exact tier for simulation. A port declares whether it claims it.

## Assets and the importer

sonarlib never ships game data. Each port has an importer that reads the user's own disc image or extracted files, then writes native packages:

- textures transcoded to GPU formats;
- meshes de-indexed and converted;
- materials described natively;
- audio converted or kept as ADPCM;
- structures converted to native layout.

The import framework (`tools/import`) provides:

- staging;
- content hashing;
- provenance records (which source file and offset produced each output);
- incremental rebuilds;
- package writing.

The format modules do the decoding. Imported packages carry a version, and the runtime refuses packages from an incompatible importer.

Some data cannot be imported ahead of time. The game may generate it at runtime: display lists built with GD calls, textures written by the CPU, render-to-texture copies. That data goes through the same format modules at runtime, cached by content hash.

## Seam audit

`tools/seam-audit` reads the port's `compile_commands.json` and `seam-policy.toml`, then reports:

- every console SDK header included outside allowed files;
- every console SDK symbol referenced outside allowed files, by category: GX, VI, PAD, AI/AX/DSP, DVD, CARD, OS, MTX;
- every transitional GX front-end call site;
- every declared edit, by kind.

It runs in CI and fails when a count rises without a policy change. Its output is the burn-down metric for each port.

## Planning a port with zkit

zkit already reads a decompilation's symbols, splits, units and objdiff report. It gives port planning three things:

- `zkit port-plan` marks which functions are matched, named and clean enough to port from.
- An SDK inventory command (proposed) lists every console API the game uses, by category and file: the measured seam before any work starts.
- A seam gate (proposed) runs the seam audit as part of `zkit gate`.

zkit's current port contract assumes rewrite ports, where the decompilation is a behavioral source for new code. Source ports need a contract variant. Its main points:

- game code is the decompilation's own source;
- edits are limited to the four declared kinds;
- transitional front-end use is tracked, not forbidden;
- the matching build must still build.

This is open question Q6 in [decisions.md](decisions.md).
