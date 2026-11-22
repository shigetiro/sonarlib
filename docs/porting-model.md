# Porting model

A sonarlib port is a source port. The decompilation's game code compiles natively, unchanged except at declared edit sites, and links against sonarlib instead of the console SDK. It is not a rewrite: the game's behavior comes from the matched decompilation, not from a reimplementation of it.

## Where a port lives

A port is a repository of its own ([decisions.md](decisions.md) D15, D48, D49). The decompilation is a submodule in it, pinned to one commit, and its files are never edited. The port's build fetches sonarlib at a commit it pins (CMake's FetchContent), from 1.0 a release, or takes a checkout given as `SONARLIB_DIR`:

```
<port>/
  decomp/              the decompilation: a submodule, as upstream has it
  <script>             the port's short commands: build, test, and sl_port.py's below
  port.toml            the manifest: the decompilation's config, configure, include roots and stand-ins for the
                       host's headers, the units replaced or left out, and the gate
  port.lock            the pin and each edit's base, written by sl_port.py
  CMakeLists.txt       native build: sonarlib fetched at its pin, sonar_port_read, the units, the seam files
  seam/                units the port replaces whole
  override/            functions the port overrides, one a file
  include/             headers the port shadows, each at its include path
  adapter/             loop hookup, game-specific kit configuration, interpolation hooks
  importer/            game asset import: reads the user's disc, writes native packages
  tests/               the game's goldens, sweeps and replays
  seam-policy.toml     the seam audit policy: which files may name which console APIs
```

The matching build is the submodule's own and is never touched. Twilight Princess's port, `tp-sonarlib`, still has sonarlib as a submodule, as the layout began, until its next step moves it to the fetch. Animal Crossing's port is still a branch of its decompilation with a `port/` directory holding the files above, until M7's step 1e moves it ([steps/m7-port-layout.md](steps/m7-port-layout.md)).

Every edit to the game's code is one of three sizes ([steps/m7-1a.md](steps/m7-1a.md)):

- **A replaced unit:** `units.replace` in `port.toml` names it, and the port compiles its own file in `seam/` instead. For a unit that is mostly seam, such as the SDK's.
- **An overridden function:** `override/<name>.cpp` or `.c`, the function's whole definition after a tag that gives its original's module, its address and the edit's kind. The build compiles it in its unit, where the original definition was, through an overlay of the unit's source that includes it. The override sees the unit's includes, statics and macros. The address finds the original again however upstream renames, splits or folds its file.
- **A shadowed header:** `include/<path>`, a whole copy compiled in place of the decompilation's header at that include path, after a tag that gives its kind.

An edit that keeps the match goes upstream into the decompilation instead, so the port has nothing to carry for it.

Each override and shadowed header declares one of five kinds, which `sl_port.py status` counts:

| Kind | Example | Form |
|---|---|---|
| Seam call site | A GX state block in a game file becomes a material created at init | The unit replaced, or the function overridden |
| Portability | Widening a `u32` pointer field, a C fallback for inline assembly, byte-swapping on load | Upstream where it keeps the match; otherwise an override or a shadowed header |
| Interpolation hook | Marking an object's draw boundary, or snapping on a teleport | An override with a one-line call through a kit macro |
| Enhancement | A culling hook that returns a wider drawing result for widescreen ([decisions.md](decisions.md) D40) | An override, with a `sonar.*` setting that turns it off |
| Change | A new item, a rebalanced rule, a hook for new content ([decisions.md](decisions.md) D34) | An override, a shadowed header or the port's own code. On or off by default, as the port chooses. |

`sl_port.py` (`python3 <sonarlib>/tools/port/sl_port.py --port <port> <command>`, which a port's script runs for it) keeps the edits and the pin:

- `new <module> <address> <kind>` starts an override from the original's definition, and `shadow <include path> <kind>` starts a shadowed header;
- `show <module> <address>` prints a function's symbol, unit and definition, and `status` the units' readiness and the edits by kind;
- `check` proves the decompilation is at the pin, unmodified, and that each edit's base is the lock's. Every configure runs it;
- `headers --out <dir> <compile_commands.json>` preprocesses each unit the port compiles with the build's command for it. It proves each unit finds its headers and reaches none of the decompilation's stand-ins for the host's headers, such as its own `stdio.h`. `[decomp] stand_ins` in `port.toml` names them, and `check` proves each exists at the pin. It names every unit that fails, with the includes that reached a stand-in;
- `libm [--nm <nm>] <object>...` proves no object the port compiles calls the host's math library ([below](#floating-point-determinism)). It reads no port: the build gives it the objects;
- `sdk [--nm <nm>] <library>...` lists the Dolphin SDK functions the port's game calls that no library or object it is given defines, such as `kits/dolphin_sdk`'s, which the build gives it: `missing <name> <uses>` for each and `ok <count>` at the end, failing if any is missing. `[sdk] units` in `port.toml` names the SDK's units by pattern, whose functions the decompilation's split and symbol files name, and the game's sources are read for calls, a macro a header defines on a function's name among them; functions of the units `[sdk] later` names, such as GX's, are left out;
- `census [--target <target>] [--nm <nm>] [--json <file>] <build dir>` builds the game's library, `<port name>_game` by default, in a configured build directory, going on past failures. It prints how many units compile and fail and how many names are missing, then `failed <unit> <errors>` for each failing unit and `missing <name> <uses>` for each name the target's objects use that nothing defines, most used first. Definers are the target's objects, the build directory's other objects and libraries, and the host's C, math, C++ and `libgcc_s` libraries; a weak symbol counts as defined. `--json` writes the same to a file. It exits 0 whatever fails. It reads Ninja's or Make's log and ELF objects by GCC or Clang, so it runs on Linux only;
- `update` moves the pin, by default to upstream's branch. It finds each override and shadowed header at the new commit and merges upstream's change to it three ways. It keeps the new pin only when the port's gate passes; a conflict or a failed gate changes nothing. A port can follow a branch of the decompilation itself instead, with `remote = "."` in `port.toml`: its own fixes that keep the match, until upstream takes them. A commit on that branch moves the decompilation off the pin, and `update` then plans from the pin and moves it to the commit, leaving the branch checked out.

An entry of `[units] replace` or `leave_out`, or of `[decomp] stand_ins`, that starts with `!` takes back what an earlier entry took, as in a `.gitignore`: the last entry that takes a unit or a header decides. `leave_out = ["psov3/PowerPC_EABI_Support/*", "!psov3/PowerPC_EABI_Support/MSL/MSL_C/PPC_EABI/Src/math_ppc"]` leaves out the runtime library but its math. Every pattern must take a unit, and a `!` pattern one an earlier pattern took. A `!` stand-in is a file or folder under an earlier stand-in that units may reach; `check` proves it exists at the pin and lies under one.

## The three seams

### 1. Middleware kits

Most console API use in a GameCube game sits inside a middleware library that the decompilation includes as source: JSystem, HSD (sysdolphin), emu64, MusyX, JAudio, or the Nintendo SDK wrappers each engine has. A kit replaces that library's hardware-facing functions and leaves its logic alone.

For example, the J3D part of `kits/jsys` replaces the backend functions of JSystem's 3D library:

- `J3DShape::draw` records a draw.
- `J3DMaterial::load` binds a material created at model load.
- `J3DMtxBuffer` hands over tagged transforms.

`J3DModel`'s animation, hierarchy and calculation code still runs as the decompilation has it.

Kits draw through retained models ([decisions.md](decisions.md) D43). The format-level part compiles the middleware's model data into core models, at import where it can, and the backend records instances of them each tick: the BMD's shapes are a model made at load, and `J3DShape::draw` gives its section's values. No kit turns the middleware's draws into core draws one at a time as the middleware issues them; only the GX front end does that, for conversion and as a test reference. Where the middleware is only a renderer, the kit replaces all of it: emu64 interprets display lists, and game code calls only its entry points and reads back nothing but its debug flags, so `kits/emu64` compiles the static lists and records each frame's, and the port's glue calls the kit from emu64's entry points ([rendering.md](rendering.md), Retained models).

Middleware versions drift between games. JSystem in Twilight Princess is not identical to JSystem in Pikmin 2. Kits therefore split into two parts:

- **Format-level code.** It converts BMD/BDL blocks, J2D layouts, or HSD object descriptions into native objects. Formats are stable across versions, so this part is shared.
- **Per-game call-site glue.** It lives in the port and adapts to the game's version of the middleware's classes.

J2D is the pattern. `kits/jsys`'s J2D (`sonar/jsys/j2d.h`) takes what J2D's drawing means, a port of a viewport, a scissor and an orthographic projection, and quads and lines in colors, through calls that know no game's version of its classes. Animal Crossing's seam file, `port/adapter/jsys_j2d.cpp`, substitutes the game's `J2DGrafContext.cpp` and `J2DOrthoGraph.cpp`: it defines every member of the two classes against the game's own header, keeps the game's arithmetic and members, and hands the kit what GX was handed, naming no GX itself. So the seam audit lists neither file, and the game's code, which calls J2D as before, calls no kit (M6 step 14c).

J2D's font is the same pattern (`sonar/jsys/font.h`, M6 step 14e). The seam file `port/adapter/jsys_font.cpp`, beside J2D's, substitutes the game's `JUTResFont.cpp`: it copies every member that uses no GX unchanged, keeps `loadImage`'s and `drawChar_scale`'s arithmetic, and gives the kit each glyph's corners, its page in the console's bytes and the position matrix J2D's seam last gave. The kit holds the glyphs drawn one after another as an open run and records it as one draw when something closes it. So the port's glue closes the run, through the kit's flush, before it records anything else into the frame, and at the frame's end before it submits: the text keeps its place among the frame's draws. The audit lists the font's seam as naming GX's texture map type in the game's signatures, and nothing of GX called.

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

Calls outside GX are counted the same way. Most are short, and a port replaces them with core calls in Portability edits that keep the original call in the matching build:

| Console call | In the port |
|---|---|
| `OSReport` | Logging |
| Data and instruction cache operations | Removed |
| Locked cache used as scratch memory, as in Twilight Princess's movie player | A host buffer; the DMA calls become copies |

The SDK's OS calls need no edits: `OSDisableInterrupts`, `OSGetTime`, the message queues, threads and alarms are defined by the SDK's glue on `kits/dolphin_os`, which binds the game's objects to core `os` ([decisions.md](decisions.md) D41). Nor do its video and pad calls: the glue defines them on `kits/vi` and `kits/pad`, so `VIWaitForRetrace` waits for the runtime's retrace and `PADControlMotor` reaches rumble through `input` ([decisions.md](decisions.md) D44). The glue is one module for every GameCube port, `kits/dolphin_sdk` ([decisions.md](decisions.md) D53); Animal Crossing's port keeps a glue of its own until M7's step 1d moves it onto the module.

Animal Crossing makes such calls from about 30 files. Most of its OS use goes through its own N64-style OS layer instead: libultra, reimplemented on Dolphin OS, with threads, message queues, timers, retrace events and controller reads. Its threads, message queues and timers are built on the SDK's OS objects, so they run on core `os` through `kits/dolphin_os` unchanged. Its retrace events are a stub the game never relies on: `padmgr` waits with `VIWaitForRetrace`, JFWDisplay paces frames, and controller reads go through `JUTGamePad` to `PADRead`, so `kits/vi` and `kits/pad` serve them unchanged too. Its math and formatting code stays as the decompilation has it.

### 3. Platform glue

Each game's port also supplies:

- **The loop hookup.** Where a tick begins and ends, and where frames are submitted.
- **Input mapping.** From sonarlib's virtual controller to the game's pad-reading code.
- **Files.** Mounting the imported packages.
- **Saves.** Mapping the game's memory-card code to sonarlib save storage.

These are usually one small file each.

A GameCube port's glue takes the same shape in every game, because the SDK calls it implements are the same. So the SDK's functions are defined once, by `kits/dolphin_sdk`, which a port links (D53; [steps/pso-6.md](steps/pso-6.md)), and the port's own glue is its seams:

- **DVD on a mounted package.** The importer's package is mounted, case-insensitive, and the DVD calls read it. The glue lists the package once into a table sorted by path, and an entry number is the index into that table. A path the game names is relative to the disc's root. A read copies its bytes when it is issued: a synchronous read returns at once, and an asynchronous one completes in interrupt context, its callback then called, as the drive's interrupt delivered it. Animal Crossing's glue completes it before the call returns, with the command block idle.
- **The main thread bound in `OSInit`.** `OSInit` binds the thread that calls it, the program's main thread, as a game thread at the SDK's main priority, after it creates main memory. The game's other threads are created through the OS glue and are game threads from the start.
- **A kit's static data from the executable's image.** A kit that treats data in the game's executable as static, as `kits/emu64` compiles the display lists there once, takes the ranges from `sl_mem_image_data` (`sonar/mem.h`): the read-only and initialized data of the image holding sonarlib, in address order, without its code or zero-initialized data. The game is linked into the executable, so its modules' data lies there too, and their registration on the console is not needed. Only ELF hosts give the ranges so far; elsewhere it gives none, and the kit treats the data as it treats data outside every range.
- **The game's memory for a kit's lists.** A kit that decodes the display lists the game builds at run time reads them in the game's memory by GameCube address, as `kits/emu64` reads the lists emu64 hands `GXCallDisplayList`. The port passes the kit the memory callback its GX address space gives (`sl_emu64_set_memory`, the same callback the front end reads lists through) once, after it creates the kit. Until then the kit refuses every such list, counted in its stats.
- **VI and PAD on their kits.** The VI calls go to `kit_vi`, so retraces, the retrace count and the post-retrace callback come from the runtime's ticks, and the game's own frame waits pace on them. The PAD calls go to `kit_pad`, which reads sonarlib's virtual controllers; with no input module, every channel reads no controller.
- **The SDK's GX units on a sink.** The SDK's own GX units are compiled for the host, with their FIFO writes going to a sink the glue keeps, in the console's byte order. Display lists the game builds go into their buffers as on the console, for a kit to decode. Addresses the units write as 32-bit values are addresses in the port's [GX address space](#gx-addresses). The FIFO unit itself is not compiled, since the glue keeps the FIFO, and the GPU's status, draw-done and draw-sync complete at once. `GXInit` runs in an init bracket of the glue's, which drops the state it writes outside a display list, as nothing reads it. While seam files are transitional, the sink hands the bytes written outside a display list to the [GX front end](#the-transitional-gx-front-end) at each `GXFlush`. Once the port is seam complete it hands them to none: such bytes are errors, counted and the first logged, but for `GXFlush`'s zeros.

## The transitional GX front end

GX knowledge is split into two parts with different rules:

- **The display-list decoder** in `formats/gx` keeps no state of its own: the caller passes in the state a list starts from. It turns GX command bytes, with the register writes they carry, into native meshes and materials. Kits use it at runtime for display lists the game builds itself (GD calls, `GXCallDisplayList` on CPU-built lists), cached by content hash.
- **The GX front end** (`gx-frontend`) is a separate, stateful library on top of the decoder. It accepts GX's command stream, the bytes the SDK's GX library writes to the FIFO, and turns them into native frames: state blocks become cached immutable materials, immediate vertices become transient meshes, and copies become copy operations. The Dolphin FIFO-log oracle in [validation.md](validation.md) feeds FIFO logs through it.

A port may link the front end to compile seam files unchanged while they are being converted. It compiles the SDK's own GX units for them, with their FIFO writes going to a host buffer that the glue hands to the front end, so the seam files' calls reach it as the console's GPU would have read them. That gave Animal Crossing's port an early boot. The ports after it never link the front end, not even to boot: a file of theirs that calls GX becomes a seam on a kit from their first build, and only their reference programs and tests run it ([decisions.md](decisions.md) D20). Where a port does link it, these rules hold:

- Core and kits never use the front end.
- `seam-policy.toml` lists every game file that uses it, each by its kind ([The first form](#the-first-form)). The seam audit reports the count and the call sites on every build. A port reaches *seam complete* when no file is transitional. Kit use of the stateless decoder for game-built lists does not count against it.
- Interpolation still works for front-end draws through owner tagging (see [time-and-interpolation.md](time-and-interpolation.md)), but it is less precise than explicit identities.
- The front end is scaffolding with an exit. A finished port's player build links none of it, and a result measured through it, for interpolation, an enhancement or performance, does not prove the library: its proof is taken again on the native path. Afterwards the front end stays in the repository for sonarlib's tests, the FIFO-log oracle and a port's reference program, and as an aid when a new system is brought up ([README](../README.md), Goals).

[decisions.md](decisions.md) D20 records this rule.

### The front end in a port

Animal Crossing's port was the first to run it ([roadmap.md](roadmap.md), M6 step 6h), and is seam complete since step 14g ([steps/m6-14g.md](steps/m6-14g.md)): `ac_port` links no front end, a test proves it, and only the reference's program, `ac_port_reference`, runs one, under `--diff` or `--reference`. Its glue (`port/adapter/dolphin_gx.c`) works this way:

- **The hand-over.** The sink appends the bytes written outside a display list to a buffer that grows. At each `GXFlush`, and before each record, the buffer is handed over and emptied. In order:
  1. bytes handed over on a thread that is not a game thread are dropped, as an error;
  2. under the reference's flags the reference takes them, into a front end through `sl_gxf_commands`;
  3. bytes written in the init bracket, `GXInit`'s state, are dropped;
  4. bytes that are all zero, `GXFlush`'s, are dropped;
  5. any other byte is an error: GX written outside a display list.

  Display lists keep their buffers: `GXCallDisplayList` writes the list's address, and the emu64 kit, or the reference's front end, reads the list through the memory callback. Errors are counted, and the first is logged with its offset.
- **Threads.** A game may begin frames on several of its threads. The console had one CPU and one FIFO, and core os's CPU model runs one game thread at a time, so the sink, the reference's front ends and the frame are shared from the game threads, one at a time, as recording is ([rendering.md](rendering.md), Threads).
- **The GX thread.** `GXSetCurrentGXThread` and `GXGetCurrentGXThread` keep the glue's thread, and the glue's `emu64_init` sets it first, as the console's `emu64_init` does, so the shutdown's cancel of the GX thread finds the thread the console's would.
- **One frame for every recorder.** On the console a frame's GX draws fall on both sides of the middleware's work: the copy out with its clear and the 2D before, the fader and the debug text after. So the frame runs from the game's own frame begin to its end, not around the kit's task: the glue begins it at the game's begin and submits it at the end, and the kits record into the frame that is open. In the reference's program the front end's draws go in as records: the frame's first is `sl_gxf_record`, and each later one, before the kit's task and at the end, is `sl_gxf_record_more`, which adds its views after what the frame holds and keeps the earlier records' meshes until the next frame. A task with no frame open, a begin inside a frame and an end with none are counted, not recorded.
- **The frame's seams.** `JFWDisplay.cpp`, `JUTVideo.cpp`, `JUTGraphFifo.cpp` and libultra's `shutdown.c` are substituted by seam files that keep the game's text and call no GX. The frame's clear goes to `kits/jsys`, `GXInit` and the FIFO's set-up to the glue, and the waits and flushes do nothing, as the draw is done at once. The GX only the reference needs, because the console's emu64 draws under the state it leaves (the display copy's set-up, the pixel format and `clearEfb`'s quad), goes to the reference's hooks, which act only under its flags.
- **The frame's clear.** GX clears the EFB as it copies a frame out, or `clearEfb` draws over it. The seam for `JFWDisplay.cpp` records that clear on `kits/jsys` in both programs ([rendering.md](rendering.md), The frame's clear), and the reference's main front end is made with `SL_GXF_NO_CLEAR`, so its records add none. The differential test's reference front end keeps its clear, as it records a frame of its own. `sl_emu64_set_clear` stays for ports whose emu64 frames have no JSystem display.

#### GX addresses

The SDK's units write memory addresses into registers. The port gives them a GX address space of 32 bits. Main memory lies at 0, to its size. After it come the ranges `sl_mem_image_data` gives, in address order, so that static data the seam files draw from, such as a texture or a font in the executable, is in reach, then the zero-initialized ranges `sl_mem_image_zero_data` gives, in address order, so that a static array the game fills at run time, such as a texture it loads, is in reach too. Each range starts at the end of the one before it, rounded up to 32 bytes, plus its own begin's offset within 32 bytes, so a pointer and its GX address agree in their low five bits. A range that would end past `0x20000000`, or past the table's 16 ranges, which both kinds share, is logged and not mapped. `OSInit` builds the table once main memory exists, and it is read-only after.

- The registers that take an address as 32-byte blocks hold 24 bits of them, 512 MiB. The SDK's units write only 21, since the console's memory is smaller, so the sites that write or read the texture image, the preload source and the copy destination take all 24, as Portability edits.
- A pointer in no region, such as one into a range left unmapped, gives address 0 and is counted as unmapped. A null pointer is no address: it gives 0 and is not counted.
- A TLUT load's address is masked to 25 bits by the front end, as by Dolphin, so a palette at or past 32 MiB is counted as unmapped, not truncated. Main memory comes first so that the game's heaps lie below that.
- The front end's memory callback gives the host pointer for a range that lies within one region, and NULL otherwise, which the front end counts as out of reach.

## 64-bit and endianness

Ports target 64-bit little-endian hosts ([decisions.md](decisions.md) D35). GameCube and Wii code assumes 32-bit pointers, big-endian data loaded in place, and its compiler's type rules. This is usually the largest single body of port work, larger than graphics.

No library can make game code 64-bit clean on its own: the fields that hold pointers and the structures read from files are in the game. sonarlib does the parts that are the same in every game, and finds the rest.

### Types and compiler rules

| Problem | Approach |
|---|---|
| The console integer typedefs are `long`: `s32` and `u32` in Animal Crossing's `types.h` and `PR/ultratypes.h`, and in the Dolphin and Revolution `types.h` of Twilight Princess. `long` is 64-bit on Linux and macOS, so every `s32` in the game changes size, not only those in edited code. Animal Crossing also defines `size_t` as `unsigned long`, which is 32-bit on 64-bit Windows. | `sonar/legacy_types.h` defines the console typedefs at fixed width and takes `size_t` from the host. The port shadows each typedef header with one that includes it (Animal Crossing's guards each until 1e). The matching build keeps `long`, because the original compiler's name mangling encodes it. |
| Signedness of plain `char` is a per-unit compiler flag in the decompilations. Animal Crossing builds its game code with unsigned `char`, and its SDK and several other libraries with signed. Twilight Princess builds its SDK unsigned, except for about 20 units (11 GameCube SDK, 9 Revolution SDK). Hosts differ too: signed on x86-64 and on Apple and Windows ARM64, unsigned on ARM64 Linux. | The CMake helper (`sonar_decomp_read_units` and `sonar_decomp_add_units` in `cmake/SonarDecomp.cmake`) reads each unit's semantic flags from the `objdiff.json` that the decompilation's configure step writes, and applies the host equivalent per unit for `char` signedness. The original's floating-point contraction flag is read too, but only to select the units that the contraction audit checks and that need `SL_FMADD` ([below](#floating-point-determinism)); host contraction is always off. Flags that only affect code generation are ignored. |
| Decompiled code puns types through pointer casts | Game units build with strict aliasing off. |
| Size assertions such as `static_assert(sizeof(X) == 0x...)` fail once pointers widen | Left out of the port's shadowed header or override (guarded to the matching build in Animal Crossing's until 1e). Project OSP's decompilation spells them `LAYOUT_ASSERT`, which its shadowed `types.h` defines empty |
| A structure that holds pointers has padding on the host that the console's did not, and code that sets each field leaves there whatever the memory held, a host pointer's half among it | A kit clears what it initializes, every byte, as an empty initializer need not clear padding. Game code that does the same is found by the clean dump compare ([platform.md](platform.md), State dumps) and fixed as an R18 site ([decisions.md](decisions.md)). |
| Switch code that assumes LP64 `long` | The inverse problem on Windows. The same typedef header fixes it. |
| CodeWarrior's extensions and intrinsics: `__declspec(section)` and `__declspec(weak)`, and `__cntlzw`, `__fres`, `__lhbrx` and their kin | `sonar/legacy_compiler.h` gives each the console's result on GCC and Clang: a section is dropped, weak is the host's weak, and an intrinsic is a builtin or a `sonar/legacy_fp.h` helper. The `sonar::legacy` target includes it before each of a port's game units, so the game's code keeps the original spellings. `__lhbrx` swaps a value's bytes, as the code that uses it means; code that uses it to read data in the console's order needs a Portability edit. MSVC is not supported yet. Animal Crossing's port keeps its own header until 1e. |
| Edits that only the port needs | In the port's override, shadowed header or replaced unit, which only the port compiles, so they need no guard. An edit that compiles to the same code in both builds, such as a declaration retyped to an address typedef, goes upstream. Animal Crossing's port guards its edits by `SONAR_PORT` in the decompilation's files until 1e. |

### Data

| Problem | Approach |
|---|---|
| Big-endian assets read in place | The importer converts assets to native layout once, at import time. A schema describes each structure's console layout (below), and `sl-schema` (`tools/schema`) generates swap-and-widen converters from it. |
| Offsets relocated to pointers in place (`JSUConvertOffsetToPtr`, HSD `.dat` relocation) | Native-layout packages store offsets widened at import into pointer-wide members. The relocation code adds its base to the widened value as before, or becomes a no-op. |
| Big-endian data an interpreter walks: a sequence whose tables are found only by running it, as jaudio_NES's sequences and the envelopes they hold | The one exception to converting at import, since the importer cannot find the fields. The data stays the console's bytes, and each read of it goes through `sl_load_be16` and its kin (`sonar/base/endian.h`) where the interpreter reads it, as a Portability edit. Data the interpreter shares with converted structures stays in the console's order everywhere: Animal Crossing's importer copies its banks' envelopes as bytes. |
| Big-endian data that arrives at run time: save files, link-cable data, e-Reader cards | Converted where the game copies it in or out. `tools/schema` generates converters in both directions for whole structures, and `sonar/legacy_endian.h` has big-endian load and store helpers for single fields. Saves are covered in [platform.md](platform.md). |
| Bitfields and byte views of integers. Bitfield order follows byte order, and a union that views a `u32` as four bytes sees them reversed. | Harmless in memory the game both writes and reads. A problem only where such a structure crosses a data boundary, so the converters handle bitfields, and the seam audit flags byte views in units that read raw data. |
| `u32` fields that hold pointers | Widen the field in the port. A decompilation can spell such fields with address typedefs that are `u32` and `int` in the matching build and `uintptr_t` and `intptr_t` in the port (Animal Crossing's `uaddr` and `saddr`), so widening one leaves the matching build unchanged. Where a field is part of an on-disc layout, the importer widens the layout. Arena guards and sanitizer replays find the fields that were missed. |
| Display lists that hold pointers (N64 `Gfx` words in Animal Crossing) | Widen `Gfx` to hold a full pointer, as libultraship does. Animal Crossing's address macro, `_GADDR`, keeps the pointer whole in the port. |
| Segment bases built by masking a pointer: emu64 sets each one to `0x80000000 + (addr & 0x0FFFFFFF)` | Segment tables hold host pointers. The five sites that mask become Portability edits that keep the pointer whole and resolve a segmented address as base plus offset. |
| Pools the game sizes in console bytes for structures that are larger on the host. Animal Crossing's jaudio carves its audio heap from a fixed array by byte counts, and its channel, sub-track and command structures are between a quarter larger and twice as large on the host, so its misc heap runs out. | The pool is grown by a Portability edit, by a margin the port shows is enough: a run that reaches its proof point, and the pool's size and use measured there. Animal Crossing grows jaudio's heap by `0x22C00` in both places that size it, the array and the size its thread passes on: `0x20000` for its structures and `0x2C00` for its bank caches, which grow with the host's banks. |
| Integer division by zero, and `INT32_MIN / -1`. PowerPC's divides give a result where x86's trap: emu64 divides by a zero tile line on purpose. | Portability edits through `sl_int_divw` and `sl_int_divwu` and their remainders in `sonar/legacy_math.h`, which give Gekko's results. |
| Undefined behavior the original compiler did not exploit: signed overflow, type punning through pointers, null checks after a dereference | Game code builds in the `exact-sim` profile with `-fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks` on GCC and Clang, which `sonar::legacy` gives the target that holds a port's game units. MSVC does no type-based alias analysis and has no documented switch for wrapping signed arithmetic, so the replay hash matrix compares its build with the others, and sanitizer replays list signed overflow sites ([decisions.md](decisions.md) R18). |

A schema is a `.schema` text file, written by hand from the decompilation's headers. Each structure gives its console name, its console size and the port's C type, then one line per field: its type, the port member it goes to, by name, and its offset from the structure's start.

```
struct ArcHeader size 0x20 type "SArcHeader"
    u32  signature      0x00
    ptr  nodes          0x08                    # an offset, widened for the game's relocation to add its base
    ptr  owner          0x0C null               # set by the game at run time
    u8   name[16]       0x10 bytes              # copied as they are
end
struct Node size 0x24 type "SNode"
    ArcHeader header    0x00                    # a structure declared earlier
    bits u32 0x20 { kind:4 count:12 index:16 }  # from the most significant bit
end
```

The types are the integer widths, signed and unsigned, `f32`, `f64`, a structure declared earlier, and `ptr`, 4 bytes. `[n]` makes an array, outermost first. `bytes` copies a `u8` or `s8` array as it is; a `ptr` keeps its value, widened, in a pointer-wide member, or with `null` leaves it 0. `bits` gives an unsigned field's bits to members from the most significant bit, as the console's compiler allocated bitfields. For each structure `sl-schema` writes `<prefix>_<Name>_from_console`, which zeroes the port structure and assigns each field converted to its member's type, `<prefix>_<Name>_update_console`, which writes the fields the schema names into console bytes already there and keeps every other byte, and `<prefix>_<Name>_to_console`, which zeroes the console bytes and then updates them. Both fail on an offset past 32 bits. The port's compiler lays out the host side, so a member the schema names wrongly fails the build, and static assertions check each array's count and each pointer's width. The output builds as C and as C++. `sonar_add_schema` (`cmake/SonarTools.cmake`) runs `sl-schema` in the importer's build and compiles the converters as C, or with `LANGUAGE CXX` as C++ for structure types only a C++ compiler reads, such as a class's nested structure.

A port member may be a path, `a.b.c`, with array counts only after the last part, so an unnamed structure's members and one member of a union are reached without a C type of their own. Two lines may not name the same path. Two structures of a schema may name the same port type, so a structure that holds one union member in one place and another elsewhere is two schemas, and a schema's type may be a union type, its lines paths into one member, for a union whose member is always the same. A union whose member another member decides is written:

```
struct Quest size 0x0C type "SQuest"
    QuestBase base      0x00
    union info 0x04 8 by base.kind      # base.kind, converted above, picks the case both ways
    case 0
        u16 deliver.item    0           # offsets from the union's start
    case 1,2
        u32 find.target     0
    else
        u8  raw[8]          0 bytes
    end
end
```

`by` names an integer member that a line above the union converts, a field, a bits member or a member of a structure field, and both directions read it from the port's structure. Without `else`, a value no case names copies the union's bytes as they are, both ways; an `else` with no lines converts nothing. Unions do not nest, but a case may hold a structure field whose schema has a union of its own. `bits` reads an unsigned field, as before, and a member written `name:<width>s` is signed, sign-extended from its top bit. Bits members may be C bit-fields, in C and in C++: each is assigned a value already in its range, and the generated source turns off the conversion warnings around its functions. `struct <Name> size <n> type "<ctype>" same` asserts at build time that the port's type has the console's layout: its size, each named member's offset and each field's element size, for a port whose structures are the card's bytes on the host. Unions decided otherwise and variable-length data are left to the port's convert code.

The port's own build has DWARF for every type its game saves, so a schema written from the game's headers is checked against it, by `sonar_add_schema_check` ([decisions.md](decisions.md) D46). The check, `tools/schema/dwarf_check.py` run in gdb's Python on the port's executable, reads each `same` structure's C type and fails, naming the schema's line and the C member, on a member no line names, a field whose element size or counts are not the member's, a structure field whose schema names another C type, a bits line that is not the C bit-fields' run in declaration order with their widths and signedness, and two lines naming one member. Unnamed members are looked through. A member inside a union a `union` line converts needs no line, nor does an arm of a union whose other arm the schema names, nor a member the port converts in its own code, listed with `PORT_CONVERTS`. A structure without `same` widens and narrows by design and is not checked. The port's build needs debug information, Debug or RelWithDebInfo, and the test is added only where gdb runs Python. Making schemas from DWARF stays undone.

The seam audit lists the remaining patterns per unit: casts between pointers and 32-bit integers, `long` in edited code, size assertions, and byte views of integers. The zkit source-port variant (D24) would report the same per function in `zkit port-plan`, which marks only readiness and the call tree. The 64-bit work is then visible before the port boots.

**32-bit host builds as a transitional step.** A port may build for 32-bit x86 on Linux and Windows to boot before pointer widening is done. Melee's existing native build does this. sonarlib supports 32-bit x86 hosts for that reason. A port is complete only as a 64-bit build:

- macOS and ARM64 hosts have no 32-bit target;
- Switch code is 64-bit;
- a 32-bit process runs out of address space with large texture packs and high render scales.

Big-endian hosts are not supported.

**Not portable: allocating below 4 GB.** A 64-bit process can try to keep allocations under 4 GB. That fails on macOS, which reserves the low 4 GB, and it is fragile elsewhere. sonarlib does not offer it.

## Inline assembly and paired singles

GameCube code uses PowerPC inline assembly and paired-single math, mainly in matrix libraries, fast copies, and hand-tuned decoders. Each block needs a C equivalent. Twilight Princess has about 80 such blocks without a C fallback; Animal Crossing's NES emulator has about 4,400 lines of assembly.

`base` provides `sonar/legacy_math.h`: the paired-single registers and instructions in C. Each function is one instruction, with its operands in the assembly's order and the console's arithmetic from `sonar/legacy_fp.h` (below): the loads and stores, with `psq_l` and `psq_st` decoding a GQR's value and its integer quantizations, the moves and sign operations, the lane arithmetic, the sums, and the estimates. It also has the integer divides, with the console's results for a zero divisor, the rotates `rotlw` and `rlwinm` with the mask's bits numbered as the assembly numbers them, and `SL_EA`, the address `d(r)` of a load or a store. `sonar/legacy_fp.h` has the scalar instructions that move between floats and integers: `fctiw` and `fctiwz`, saturated as the hardware does and giving the register they write, `stfiwx`, and `lfd` of a doubleword held as two words. It also has the double fused forms, `fmadd` and its relatives.

A port's C fallback transliterates its assembly line for line onto these functions and keeps its register names, so a reviewer reads one against the other and the fallback computes the console's bits. The fallbacks live in the port's tree beside the assembly they replace. For the SDK's matrix library (`PSMTXConcat` and its relatives), they sit in the decompilation's own `mtx` sources. `base` holds no copy of the console's libraries. A port may disable a feature whose assembly is not yet converted, such as the NES emulator, and report it as unsupported.

## Floating-point determinism

Gameplay that must match the original to the bit needs the same floating-point results. Replays, online play, and any game whose physics drives event triggers need it. A port that claims Exact-tier simulation ([decisions.md](decisions.md) D26) follows the rules here, and [validation.md](validation.md) tests them.

### Where results can differ

| Source | Console | Host, by default |
|---|---|---|
| Fused multiply-add | The original compiler fused `a * b + c` into one instruction, rounding once, in every unit built with `-fp_contract on`. That covers the game code of Twilight Princess and Melee. Animal Crossing builds its game code with it off and its audio and runtime libraries with it on. | Where the target has the instruction, GCC in its default mode fuses across statements and Clang within an expression. Recent MSVC fuses only with `/fp:contract` or `/fp:fast`. |
| Reciprocal estimates | `fres` and `frsqrte` return table-based estimates, used through the `__fres` and `__frsqrte` intrinsics (Melee has about 50 uses) | No equivalent; the closest host instructions give different bits |
| Float-to-integer conversion | `fctiwz` saturates out-of-range values | An out-of-range cast is undefined in C; x86 returns `0x80000000` for both directions |
| Single-precision multiply | When the second factor still holds an unrounded double, the hardware first rounds it to a 25-bit significand | Correct IEEE rounding |
| Denormals | A game may set the non-IEEE bit in `FPSCR`, which flushes denormals to zero | Denormals kept |
| Math library | The game links the decompilation's own MSL math (`sin`, `cos`, `sqrt` and others) | Each platform's libm returns different last bits |

Single and double operations whose inputs are already correctly rounded give the same results on both, so only the cases above need work.

### Rules

- **No contraction.** Game code builds in the `exact-sim` profile: `-ffp-contract=off` on GCC and Clang, `/fp:precise` without `/fp:contract` on MSVC, SSE2 or NEON math, never x87, and no fast-math flags.
- **Explicit fusion.** Where the original fused, the source says so with `SL_FMADD(a, b, c)` and its `FMSUB`, `FNMADD` and `FNMSUB` siblings. In the matching build each macro expands to the plain expression, which the original compiler fuses as before, so matching is unchanged. In the port each expands to `fmaf` or `fma`. Hosts with hardware fused multiply-add (x86-64-v3, ARM64) run it at full speed; others fall back to a correct, slower software version.
- **Console operations through `sonar/legacy_fp.h`:**
  - `fres` and `frsqrte`, from the hardware's estimate tables;
  - saturating float-to-integer conversion;
  - the single-precision arithmetic, with the 25-bit operand rounding of multiplies and one rounding for fused results, which `legacy_math.h`'s lane operations use;
  - single loads and stores as `lfs`, `psq_l`, `stfs` and `psq_st` convert them: exact loads, truncated stores, and `psq_st` flushing denormals;
  - the `FPSCR` non-IEEE bit, mapped to the host's flush-to-zero and denormals-are-zero modes.
  
  `sonar/legacy_compiler.h` maps the `__fres`, `__frsqrte` and `__fabs` intrinsics to these helpers ([above](#types-and-compiler-rules)), so a port makes no edit for them.
- **The decompilation's math library.** The port compiles the game's own MSL math sources and never calls host libm from game code. `sonar/legacy_libm.h`, which `sonar::legacy` forces into a port's game units after `legacy_compiler.h`, renames the C library's math functions, and fdlibm's internals, to `sl_legacy_` names: the game's `sin` and MSL's definition of it are both `sl_legacy_sin`. A macro renames them, not an assembler label, so the compiler folds none of them as builtins. The header declares each with its standard prototype, but those the console's headers declare otherwise (`sqrt` on `float`, `sqrtf` and `fmodf` inline, and MSL's `__fpclassifyf` and `__fpclassifyd`). The math library's own units define `SONAR_LEGACY_LIBM_UNIT`: the host's `NAN`, `INFINITY` and classification macros are undefined there, so MSL's take their place, with the console's NaN, and the functions MSL defines inline in several units are weak. `sl_port.py libm` checks the objects of the port's game units and its MSL, and fails on any call into the host's math library but `fma` and `fmaf`, `SL_FMADD`'s ([steps/pso-3.md](steps/pso-3.md)). MSL's own fused multiply-adds are not yet `SL_FMADD`, so its results can still differ in the last bit where the original fused.

### Finding the sites

Exactness is checked by tools, not by reading code:

- **Contraction audit.** For every function in a unit built with `-fp_contract on`, zkit counts the fused instructions in the original binary and the explicit fused calls in the port's build of the same function. Any function where the counts differ is reported, with its fused instructions listed. The count drops to zero as `SL_FMADD` edits land.
- **Cast overflow.** UndefinedBehaviorSanitizer's float-cast-overflow check runs during replays and reports every cast that relied on `fctiwz` saturation.
- **Replay divergence.** The determinism tests in [validation.md](validation.md) report the first tick and variable that differ, which locates whatever the audits miss, such as a 25-bit rounding site.

## Assets and the importer

### Bring your own game

A port is distributed as source only, like other decompilation ports. Nothing compiled from the game and nothing derived from its data is distributed: no game executables and no packages. The player builds the port from their own copy of the game:

1. **Verify.** The build checks the player's disc image against the disc IDs and revisions the port declares, and the SHA-1 of the files it uses (`sl-disc verify`), such as the executable the decompilation pins. Files are hashed rather than the whole image, so a trimmed or scrubbed image verifies too. Each revision the port supports has its own build configuration, as in the decompilation; an unknown image stops the build with its ID and hash.
2. **Extract.** Data linked into the original executable is extracted from the player's disc into the build tree. Animal Crossing links about 16,000 data blobs into its executable; the decompilation's build already extracts them for the matching build, and the port build reuses that step. Linked data the game reads in place as structures, rather than as bytes, is converted when the port is built, by a tool of the port's that calls sonarlib, and the port compiles the result in its place: Animal Crossing's system font is put in the host's byte order, and its boot jingle's bank and wave set are laid out by `kits/jaudio` ([audio.md](audio.md), Kits).
3. **Compile.** Game code compiles natively, as above.
4. **Import.** The importer writes native packages from the disc (below).

A PAL disc selects the game's language the way the console did, from the system language setting ([platform.md](platform.md)). Steps 1 to 4 run on private machines in the port's own testing too; public CI covers the library and synthetic tests only ([validation.md](validation.md)).

### Import

Each port has an importer that reads the user's own disc image or extracted files, then writes native packages:

- textures transcoded to GPU formats;
- meshes de-indexed and converted;
- materials described natively;
- audio converted or kept as ADPCM;
- structures converted to native layout.

The importer is a host program of the port's, built with sonarlib's tools (`SONAR_BUILD_TOOLS`), that links the import framework, `sonar::import` (`tools/import`, `sonar/import.h`), and its schema converters. It begins an import with the disc (an image, or a directory in `sl-disc`'s extracted layout), the package to write, a cache directory, and its own id and version. Then it adds one entry per file in the package: the entry's path, the disc files and byte ranges it reads, a named and versioned recipe, and a convert function that writes the entry's bytes. The framework provides:

- input reads: disc paths found without regard to case, as the console's DVD library found them;
- incremental rebuilds: each convert's output is cached under a hash of the importer's id and version, its build's ABI, the recipe and its version, and the input bytes, so a second run converts only the entries whose inputs or recipe changed;
- provenance records: the disc's ID and revision, each entry's recipe, and each input's disc path, offset, size and SHA-1;
- package writing: one file, written atomically, with the same bytes for the same disc and entries in any order.

A failed add fails the whole import, and the package from the last run stays as it was. `sl-package` lists a package with its provenance, verifies it and extracts its entries.

An archive the game mounts stays whole: it is one entry, and the game's own archive code reads it as written, so no Portability edit is needed. Its files cannot be entries of their own, because the game mounts archives by name, reaches their files by offsets from where it loaded them, and may depend on the directory's order. The importer converts the directory to the host's layout and byte order through the game's own structure types. Where a host structure is larger than the console's, as JKR's file entry is with its pointer member on a 64-bit host, the directory is laid out again at the host's sizes, and the file data that follows it keeps every offset. Names, order and sizes are the console's.

A file a port's rules name is converted in place in the archive's data, at its offset and size: integers change to the host's byte order at the same width. Texels stay in the console's order, as kits/emu64 reads them. Palettes are swapped to the host's order, since emu64 copies a palette's entries in the host's byte order. Text and byte strings stay as they are. Files no rule names keep the console's bytes until a port converts them; the port's notes list them. Structure types only a C++ compiler reads, such as a class's nested structure, take `sonar_add_schema`'s `LANGUAGE CXX` (Data, above). Animal Crossing's importer, `port/importer` in ac-decomp-sonar, is the first, and its `port/NOTES.md` lists the package's entries and each archive's converted files.

The format modules do the decoding. A package records its format version, its importer's id and version, and its build's ABI (pointer and `long` sizes, byte order), and hashes its tables and each entry's data. The program mounts it as `game:` ([platform.md](platform.md), Files) with the id and version it expects, and `fs` refuses one from another importer, version or ABI. When the importer's version changes, the build imports again from the verified disc, so players never handle packages by hand.

Some data cannot be imported ahead of time. The game may generate it at runtime: display lists built with GD calls, textures written by the CPU, render-to-texture copies. That data goes through the same format modules at runtime, cached by content hash.

### Statically linked modules

GameCube and Wii games load relocatable modules (RELs) for actors and scenes. A port links them statically. The adapter calls each module's prolog and epilog at the points where the original loaded and unloaded it, so module setup and teardown run in the original order. Static constructors that allocate from a game heap before the heap exists become Portability edits.

On the console, a module unloaded and loaded again started with fresh `.data` and `.bss`. Each module's data is linked into its own section, and the adapter keeps a copy of its initial contents. Before calling a prolog again, it restores the data and clears the `.bss`, so the module starts as it did on the console.

The game's global `operator new` and `delete` are wrapped. Allocations from threads the game does not own, or before the game's heaps exist, go to the host allocator; `delete` picks the allocator by address range. The host compiler's sized (`std::size_t`) and aligned (`std::align_val_t`) forms of each are defined the same way, so no form bypasses the rule: a host allocation honours the alignment asked.

The rule asks core os which thread is running, which takes os's lock, so sonarlib never reaches the game's `operator new`. Its base system allocator takes memory from the C allocator (`posix_memalign` and `free`, or `_aligned_malloc` and `_aligned_free` on Windows), never the replaceable global `operator new`, so what sonarlib allocates through `sl_mem_alloc` never meets the rule, and growing a pool under os's lock cannot re-enter it. The `base_alloc_new` test checks this by replacing every form. What the host's C++ library allocates for sonarlib, such as `std::thread`'s state, does meet the rule, but on the main thread at start-up, outside any of core's locks. On a game's thread sonarlib calls nothing of the C++ library that allocates, such as `std::stable_sort`, which takes a buffer: `kit_emu64_new` replaces every form and checks that the emu64 kit's entry points make no call to them outside a host scope over its tasks' paths.

The game's `operator new` serves every C++ library in the process, not only the game: a GPU driver's shader compiler, such as lavapipe's LLVM, allocates through it while sonarlib's GPU sink compiles a pipeline on a game thread. So sonarlib opens a host scope (`sl_mem_host_scope_begin` and `_end`, `sonar/base/alloc.h`) around every call into the render module, the one module a game thread calls that reaches platform C++ code. The rule asks `sl_mem_host_scope` first, a thread-local read, and sends what a thread inside a scope asks for to the host allocator. A port's glue can open a scope around platform code it calls itself.

## Seam audit

`tools/seam-audit` reads the port's `compile_commands.json` and `seam-policy.toml`, then reports:

- every console SDK header included outside allowed files;
- every console SDK symbol referenced outside allowed files, by category: GX, VI, PAD, AI/AX/DSP, DVD, CARD, OS, MTX;
- every transitional GX front-end call site;
- portability patterns ([64-bit and endianness](#64-bit-and-endianness)): casts between pointers and 32-bit integers, `long` in edited code, size assertions, byte views of integers in units that read raw data;
- every declared edit, by kind.

It runs in CI and fails when a count rises without a policy change. Its output is the burn-down metric for each port.

### The first form

The tool built so far (`sl-seam-audit`, built with `SONAR_BUILD_TOOLS`; [roadmap.md](roadmap.md), M6 step 6h) covers the categories and their files. The portability patterns and the declared edits by kind are left for later.

```
sl-seam-audit --policy <seam-policy.toml> --commands <compile_commands.json> --root <dir>
```

- **The files.** Each entry of `compile_commands.json` names a translation unit, its `file` absolute or relative to its `directory`. A file named twice counts once, and one outside `--root` is skipped and counted. A decomp often builds one unit from several sources, so a quoted `#include` of a file that is not a header (its extension is not `.h`, `.hh`, `.hpp`, `.hxx` or `.inl`) is followed as the compiler resolves it: the including file's directory, then the command's `-iquote` directories, then its `-I` directories, each relative to `directory`. The included file is scanned as a file of its own, under its own path and entry, once however many units include it, and its own includes are followed the same way. One that resolves nowhere, or outside the root, is skipped and counted.
- **The scan.** Each file's own text is scanned with comments and string and character literals blanked. Nothing is preprocessed, so both branches of a Portability edit count, and headers are not scanned. A category's *name* is an identifier made of one of its prefixes followed by an upper-case letter or a digit: `GXBegin` and `GXColor`, not `GX_TF_CI4`, since the game's data carries the constants. A *call* is a name followed by `(`. An *include* is an `#include` whose path is one of the category's headers or lies under one ending in `/`. A file *uses* a category when it holds a name or an include of it.
- **The kinds.** An entry's `kind` says what its files are:
  - `transitional`: a seam file still on the SDK, to convert.
  - `list`: a file whose calls build display lists that a kit decodes as data, on the policy's word, as Animal Crossing's `m_play.c` builds the copy list `kits/emu64` takes ([roadmap.md](roadmap.md), M6 step 14b). Its calls are not converted, since nothing runs them: the kit reads the list they wrote.
  - `sdk`: the SDK's own units; `glue`: the port's.
  - `reference`: a file built only into a reference program, which a test draws the original through ([A port's measured run](#a-ports-measured-run)), on the policy's word; the port's build keeps it out of the player's program.
  - `types`: a file that names a category's types or data or includes its headers, and calls nothing. A call in it fails the audit.
  - `unsupported`: a file the port builds but never runs, a part of the game it does not support, which the entry's note names, on the policy's word.
- **The report**, to stdout: `unlisted <path>:<line> <name or header>` for each file that uses a category with no entry for it, at its first use, and `called <path>:<line> <name>` for each `types` file that calls one, at its first call, both in the files' path order; `stale <entry> <path>` for each entry no file uses any more, in the policy's order, of every kind but `sdk` and `glue`, which never are; then for each category `seam <category> transitional <files> calls <sites> list <files> reference <files> types <files> unsupported <files> sdk <files> glue <files> unlisted <files> called <files> stale <entries> skipped <files>`, where `calls` counts the call sites in transitional files alone, and a `list` file's are not among them. It exits 0 when nothing is unlisted, called or stale, 1 otherwise, and 2 on wrong arguments or an input it cannot read or parse, naming the file and line. A new use fails until the policy lists it, a converted file fails until its entry goes, and a `types` file fails at its first call. *Seam complete* is `transitional 0`.

The policy is in core's TOML subset. It has no arrays, so a list is a blank-separated string, and paths cannot be keys, so each entry is a table with a name of its own:

```toml
[category.GX]
names = "GX"                            # identifier prefixes
headers = "dolphin/gx.h dolphin/gx/"    # include paths: the same, or under a prefix ending in '/'

[file.jfw_display]
path = "src/static/JSystem/JFramework/JFWDisplay.cpp"  # from --root; a directory ends in '/'
category = "GX"
kind = "transitional"   # or sdk, glue, list, reference, types or unsupported: The kinds, above
note = "the frame's clear and copy; the 2D's port and fader"
```

A key the tool does not know is an error, and so is a `kind` other than those seven. The longest `path` that holds a file decides its entry.

## A port's goldens

A port proves its pictures against Dolphin running the player's own disc ([validation.md](validation.md), Port goldens). It needs three things of its own:

- **A scenes file** in `port/tests/`: each scene a frame named by the game's state, `<name> <key>=<hex> ...`, where a key is a variable both sides can read: a frame counter, a fader's state, the running game state. A key whose value differs on the two sides, such as a function's address, takes a `ref:` and a `port:` value. So does a counter where Dolphin's dumps trail the keys by a different number of frames than elsewhere in the run, measured by comparing the dumps on either side of the scene's.
- **The keys, read natively.** The port's adapter reads each variable where the game keeps it, through an accessor in the game's file under `SONAR_PORT` when it is static, and hands the frame's keys to `sl_goldens_frame` (`sonar/goldens.h`) after the frame's tick, before the next frame begins. Its run with the goldens on uses the GPU sink with nothing opened on the desktop, and its main thread serves the captures with `sl_goldens_serve`. The VI glue passes `VIConfigure`'s and `VIConfigurePan`'s rectangle to the VI kit (`sl_vi_configure_pan`), so the port writes what the VI shows.
- **A test** that runs `sl-capture dolphin` with the keys' locations at the decomp's symbols, the port's capture run, and `sl-capture compare`, skipped without the disc, Dolphin or lavapipe. It runs the capture again in wider displays (`sl_goldens_display`; Animal Crossing's `--display`), at 16:9 and 21:9, each frame's middle compared with the same reference (`sl-capture compare --added`), and in a wide display with widescreen off, whose frames must be the first run's byte for byte.

Where the game seeds random numbers from the clock, the port takes the reference's seed from `sl-capture`'s trace. A scene that fails is a finding to settle, in the game's edits, a kit or the front end, never by loosening the tolerance.

## A port's measured run

A port times its own frames with `sonar/measure.h` ([validation.md](validation.md), Performance budgets, Measured runs), as the merging steps that follow M6 need. Its run is a flag of its own (Animal Crossing's `--measure`):

- **The run.** It is headless and deterministic, as the port's plain run is, but on the GPU sink with no window. The main thread opens the module after `sl_render_init`, with the tick limit as the most frames to keep for the medians, and calls `sl_measure_serve`, which presents each frame handed over. With no present rate it presents each frame once, at alpha 1. At a display's rate (Animal Crossing's `--present-hz`), it presents each frame at each of the display's times in the frame's tick, at the clock's alpha, as the frame-rate sweep needs ([validation.md](validation.md), Frame-rate sweep).
- **The frames.** The port's glue calls `sl_measure_frame` after each `sl_frame_submit`, from the frame where the measured part begins (in Animal Crossing, the one that holds play's first task). The game thread waits there until the frame is presented, so no later frame is submitted meanwhile, and each frame's counts are its own.
- **The end.** At the tick limit, on the game thread, the port calls `sl_measure_stop` and prints its line from `sl_measure_get_stats` and `sl_render_get_stats`: the frames and ticks measured, each time's median, maximum and total, and what the presents drew. A presents line follows it: the display's rate, the presents, those held, the display times late, the frames dropped, any present going backward, the pairs, and the snaps by cause, with the unexplained ones apart. Printed there, at a retrace, everything but the times is the same run after run, and a test holds those.
- **The reference.** Where a kit compiles a middleware's models, the port keeps the original middleware too, drawing every frame through the GX front end in place of the kit, in a test program of the same build that the player's program does not link (Animal Crossing's `ac_port_reference --reference`, the console's emu64). It is measured the same way, at no present rate, so each step that merges draws is measured against the step before it and against the original. It is checked as the kit is, by the port's goldens and by a run whose game is the plain run's.

The port's notes keep the numbers of a stated host, its GPU, driver and build type, as its baseline.

## A port's profile-guided build

A port builds with sonarlib's profile-guided build (`cmake/SonarProfile.cmake`, M6 step 16r) as the library does, by the cache setting `SONAR_PROFILE`, with no source of its own. Every target that links `sonar::base`, the game's code among them, is built to count its branches and calls, then built again from the counts:

1. **Generate.** Configure with `-DSONAR_PROFILE=GENERATE`, build, and run `ctest -L profile_training`. The port's preparations run first, then `profile_training_reset` removes the counts they and the build's own tools wrote as they ran, then the port's training runs write theirs into `SONAR_PROFILE_DIR`, by default the build's `profile/`. A run that ends by `_Exit` or `_exit`, as Animal Crossing's does, writes them too: the library wraps both in that build alone.
2. **Use.** Configure the same tree again with `-DSONAR_PROFILE=USE` and build. A function no run reached is built as without a profile; a source changed since its counts warns and is built without them.

The training is what a player runs. A port's tests check what a player's runs never do: headless runs, unpaced windows, lavapipe, hashed frames. Trained on them, a build leaves the code play runs cooler than it is, and step 16r's prototype saved less so. So a port declares its training runs alone:

- `sonar_profile_training(<name> [PREPARE ...] COMMAND ...)` adds a test, `profile_training_<name>`, in the GENERATE build alone, run with SDL's offscreen video and dummy audio, so nothing opens on the desktop or plays. `PREPARE` adds `profile_training_<name>_prepare` before the reset, so its counts are dropped, for what the run needs made first, such as a recording of play to replay;
- `sonar_profile_train_with(<test>...)` puts tests already added in the training.

Animal Crossing's preparation records a new town saved, then loaded and walked, and its training plays the walk `--live`, as a player's window plays, in a virtual window on the host's own device, with the limiter at 120 and at 1000 fps. It is not the walk a measure plays, so a measure of the build does not replay its training. A port's counts are its host's and its source's: they are not kept in its tree, and a build from them is no player's default.

## Planning a port with zkit

zkit already reads a decompilation's symbols, splits, units and objdiff report. It gives port planning three things:

- `zkit port-plan` marks which functions are matched, named and clean enough to port from.
- An SDK inventory command (proposed) lists every console API the game uses, by category and file: the measured seam before any work starts.
- A seam gate (proposed) runs the seam audit as part of `zkit gate`.

zkit's port contract is written for rewrite ports, where the decompilation is the behavioral source for new code. Source ports use a contract variant ([decisions.md](decisions.md) D24), with these terms:

| Contract area | In the source-port variant |
|---|---|
| Behavior authority | Kept for what the port keeps from the original. The game code compiled into the port is the matched decompilation itself. A function that exists only as assembly cannot be compiled for the host, so it is an unsupported boundary until it is matched. |
| Architecture of its own | Applies to sonarlib, kits and the port's own code. Game code keeps the original's structure, because changing it would break the matching build and upstream merges. |
| SDK and GPU shims | Replaced. The transitional GX front end may run listed seam files at runtime while they are converted. The seam audit counts every use, and *seam complete* means no transitional file. |
| Fidelity tiers, markers, registry | Kept unchanged. sonarlib's tiers are the contract's tiers. |
| Original sharing first | Kept. A seam replaces the shared middleware owner, never single call sites ([decisions.md](decisions.md) D14). |
| Simulation never depends on presentation | Kept. Game code sees ticks only; sonarlib gives it no frame time. |
| Time | Kept. sonarlib's retained frames are the default shared presentation mechanism; a port with its own renderer uses state sampling instead. The frame-rate sweep is the required check either way. |
| Content | Kept. Original formats on disc are read only by the importer, and the game loads converted packages. Data the game builds at runtime goes through the format modules ([Import](#import)). |
| Edits | New. Every edit is a replaced unit, an overridden function or a shadowed header of one of the five declared kinds, in the port's own files; the decompilation's are never edited, and the matching build is upstream's own. |
| Changes to the game | New. A port may change rules, add content and systems, and replace parts ([decisions.md](decisions.md) D34). Changes are Change edits or the port's own code, marked Liberty, and parity tests skip what they change. |

The variant is still being written. The terms above are what sonarlib relies on.
