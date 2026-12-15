# Kits and formats

A kit stands in for one of the console's libraries where it meets the hardware: a Dolphin SDK library, or middleware
such as JSystem or MusyX. A format module reads the console's data: GX's textures and display lists, disc images,
memory cards and archives. This page says what each is for, so you can choose what a port links, and the rules a port
follows when it calls them.

## Where kits fit

A port compiles the game's code for the host and replaces what talked to the hardware at seams
([The three seams](porting.md#the-three-seams)). Kits replace the hardware-facing functions of the game's middleware:
the port's seam file, which substitutes a middleware source file, keeps the middleware's arithmetic and members and
hands the kit what GX was handed. The port's own seam files replace the game's files that call GX directly. Both draw
with `sonar/render.h` ([Rendering](rendering.md#seams-kits-and-the-renderer)).

A kit translates nothing per draw. What its middleware draws from, such as emu64's display lists or Ninja's models,
compiles once into the renderer's models, textures and materials, at import for the game's files or at first use for
the executable's data, and each tick records instances of them. Geometry the game makes anew each tick, such as J2D's
quads, is recorded as a frame mesh. A display list the game builds for `GXCallDisplayList` is decoded as data by the
GX format module, and an EFB copy in it becomes the renderer's copy. A kit describes its middleware's TEV stages and
pixel state as a classic material, which the GPU sink compiles into shaders for that material alone
([Classic materials](rendering.md#classic-materials)). A general shader that interprets materials remains as a
temporary fallback, and a port must not rely on it.

The Dolphin SDK's other libraries are the same in every game, so one kit defines their functions once, under the
SDK's own names ([The Dolphin SDK kit](#the-dolphin-sdk-kit)), and game code that calls them stays as the
decompilation has it. GX is not in that kit or any other. The GX front end under `sonar/dev/` is test scaffolding that
no kit, format module or player's build links ([The GX front end](porting.md#the-gx-front-end)).

## Rules for kits

### Kits are called from seams

A port calls kits only from its own files: the seam files it substitutes for the middleware's or the game's, and its
start-up. The game's code calls no kit and no `sl_` function. It keeps calling the SDK's functions, which the Dolphin
SDK kit defines, and its MusyX keeps calling the MusyX hardware layer's, which the MusyX kit defines. `sl-seam-audit`
checks a port's build against this ([The seam audit](porting.md#the-seam-audit)).

### Kits keep the library's names and meanings

A kit keeps the meanings of the library it stands in for, so a seam passes values straight through. Each kit function
names the function it stands for in its comment: `sl_vi_init` is `VIInit`, and `sl_pad_read` is `PADRead`. Constants
keep the library's values (`SL_VI_TV_PAL` is `VI_PAL`), results keep the library's codes, and structures keep the
console's layout: `sl_pad_status` is `PADStatus` field for field, and the dolphin_os kit works on the game's own
`OSMessageQueue` at the game's address. The Dolphin SDK, MusyX and AVE-TCP kits go further and define their library's
functions under the library's own names.

### Lifetimes

A kit for a library the process has one of starts with `sl_<kit>_init(desc)` and stops with `sl_<kit>_shutdown()`:
the vi, pad, card, Dolphin SDK, MusyX and AVE-TCP kits, and the JAudio kit's DSP renderer. A second init returns
`SL_ERROR_ALREADY_INITIALIZED` until shutdown, except `sl_pad_init`, which repeats as `PADInit` did. The dolphin_os
kit has no init: it binds each SDK object to a core os object as the game initializes it, and `sl_dolphin_os_reset`
forgets every binding, for a port that stops core os and starts it again.

A kit for middleware with objects of its own makes one with `_create` and frees it with `_destroy`, such as
`sl_emu64_create` and `sl_jsys_j2d_create`. These make renderer resources, so they are made after the render module
starts and destroyed before it stops.

Kits rest on core and on the format modules they declare. Only the Dolphin SDK kit rests on other kits: the SDK
library kits below.

## Choosing what to link

| The game uses | Link | Headers |
|---|---|---|
| The Dolphin SDK's OS, VI, PAD, CARD, DVD, AR, AI, DSP or matrix functions | `sonar::kit_dolphin_sdk`, which brings `kit_dolphin_os`, `kit_vi`, `kit_pad` and `kit_card` | `sonar/kit/dolphin_sdk/dolphin_sdk.h`, `layouts.h`, `layout_check.h`, `render_mode.h` |
| emu64, which draws the N64's display lists through GX | `sonar::kit_emu64` | `sonar/kit/emu64/emu64.h`, `gfx.h` |
| JSystem's J2D, `JUTResFont`, `JFWDisplay`, extended textured/TEV J2D, JParticle & ScreenFX | `sonar::kit_jsys` | `sonar/kit/jsys/j2d.h`, `j2d_ex.h`, `font.h`, `display.h` |
| JSystem's J3D 3D models, shapes, TEV/indirect materials, lighting, fog & EFB copies | `sonar::kit_j3d` | `sonar/kit/j3d/j3d.h` |
| JAudio's DSP microcode (JAudio1/jaudio_NES & JAudio2 with AutoMixer/FX lines) | `sonar::kit_jaudio` | `sonar/kit/jaudio/dsp.h`, `jaudio1.h`, `jaudio2.h`, `nas_rom.h` |
| MusyX (hardware layer only) | `sonar::kit_musyx` | `sonar/kit/musyx/musyx.h`, `layouts.h`, `layout_check.h` |
| MusyX (full clean-room runtime replacement) | `sonar::kit_newsyx` | `sonar/kit/newsyx/newsyx.h`, `layouts.h`, `layout_check.h` |
| Sega's Ninja library or Ginja | `sonar::kit_ninja` | `sonar/kit/ninja/ninja.h`, `screen.h` |
| AVE-TCP, the broadband adapter's TCP/IP stack | `sonar::kit_avetcp` | `sonar/kit/avetcp/avetcp.h`, `layouts.h`, `layout_check.h` |
| GX data, in seam files or the importer | `sonar::fmt_gx` | `sonar/fmt/gx/texture.h` and the others in [Formats](#formats) |
| A disc image | `sonar::fmt_disc` | `sonar/fmt/disc/disc.h` |
| Memory card images and GCI files | `sonar::fmt_card` | `sonar/fmt/card/card.h` |
| Sega's PRS compression | `sonar::fmt_prs` | `sonar/fmt/prs/prs.h` |
| CRI's AFS archives | `sonar::fmt_afs` | `sonar/fmt/afs/afs.h` |
| CRI's Sofdec (SFD) movies | `sonar::fmt_sfd` | `sonar/fmt/sfd/sfd.h` |
| Nintendo's Yaz0 compression | `sonar::fmt_yaz0` | `sonar/fmt/yaz0/yaz0.h` |
| Nintendo JSystem's RARC archives and BTI (`ResTIMG`) texture headers | `sonar::fmt_rarc` | `sonar/fmt/rarc/rarc.h`, `bti.h` |

Built-in kits live under `kits/` (cross-platform kits such as `kits/ninja`) or `kits/<system>/` (GameCube/Wii kits
under `kits/gc/`), and built-in formats under `formats/` (cross-platform/cross-gen `afs`, `prs`, `sfd`, `yaz0`) or
`formats/<system>/` (GameCube/Wii formats under `formats/gc/`). Every built-in kit and every third-party kit built
outside sonarlib uses `sonar_add_kit()` (`cmake/SonarKit.cmake`), `-DSONAR_EXTRA_KITS`, and `<sonar/kit.h>`; see
[Writing a kit](writing-a-kit.md).

`sonar::sonar` holds every module but the AVE-TCP, Dolphin SDK, MusyX and NewSyX kits. Those define names that are not
sonarlib's API, so each is a static library in every build, linked beside it, and its functions take no `SL_API`:

```cmake
target_link_libraries(my_port PRIVATE sonar::sonar sonar::kit_dolphin_sdk sonar::kit_musyx sonar::kit_avetcp)
```

## Kits

### The SDK library kits

Four kits put the SDK's libraries on sonarlib's modules. A port reaches them through the Dolphin SDK kit and calls one
itself only to set it up in a way the SDK's init cannot.

The dolphin_os kit binds the SDK's message queues, threads, mutexes, conditions and alarms to core os objects, and
gives the interrupt state, the time base, main memory and its arena, and reset. Each object is the game's own struct at
the game's address, with its host layout declared by the kit (`sl_dolphin_os_message_queue` for `OSMessageQueue`).
Threads are the exception: the kit keeps a thread's state with its binding and never reads or writes the game's
`OSThread` ([Threads, time and memory](threads-and-memory.md)).

The vi kit runs the SDK's retrace on the runtime's retrace clock, with the pre- and post-retrace callbacks in
interrupt context. A frame buffer or black the game sets takes effect at the next retrace after `VIFlush`. It presents
nothing, since frames go through the renderer ([The retrace clock](time-and-frames.md#the-retrace-clock)).

The pad kit reads input's ports 0 to 3 as the SDK's four channels, as `PADStatus` in analog mode 3, from the retrace
view or the tick view, and drives the motors through input's rumble
([The SDK's PAD calls](windows-and-input.md#the-sdks-pad-calls)).

The card kit is a virtual memory card in two slots, with the card library's semantics and results. Every change
reaches the save store before the call returns, one save per card file in the GCI layout. Views let the game read and
write its files in the host's layout while the card keeps the console's bytes. `sonar/kit/card/store.h` reads and
changes a store's cards outside a running game, for tools such as `sl-card` ([Files and saves](files-and-saves.md)).

`VIInit` and `CARDInit` keep the vi and card kits as the port set them up if the port started them first, so a port
that needs card views starts the card kit before the game's `CARDInit`. The pad kit is
set up through `sl_dolphin_sdk_desc.pad_tick_view` instead, since `PADInit` would replace a port's own `sl_pad_init`.

### The Dolphin SDK kit

`sonar::kit_dolphin_sdk` defines the SDK's functions under their own names with C linkage, on the kits above and on
core. No sonarlib header declares them; the game declares them through its decompilation's SDK headers. The kit's
`sl_` API is its set-up, in `sonar/kit/dolphin_sdk/dolphin_sdk.h`, and the SDK's render modes in `render_mode.h`:

```c
sl_dolphin_sdk_desc desc = {SL_SIZE(sl_dolphin_sdk_desc)};
desc.tv_format = SL_VI_TV_NTSC;
desc.pad_tick_view = 1; /* the game reads its pads once a frame */
sl_result result = sl_dolphin_sdk_init(&desc); /* once, before the game's OSInit */
```

The desc also sets the main memory and ARAM sizes and the mount `DVDInit` reads as the disc, `game:` by default; the
header gives each field's default. The SDK's own init functions start the kits they stand on: `OSInit` creates main
memory, and `VIInit`, `PADInit` and `CARDInit` start the vi, pad and card kits. `sl_dolphin_sdk_shutdown` stops what
they started.

Three calls connect the kit to others. `sl_dolphin_sdk_set_dsp` registers the DSP microcode that answers the DSP
library's mailboxes; with none, the DSP takes no task. `sl_dolphin_sdk_get_aram` hands out ARAM's host memory, which
AR's and ARQ's addresses index from 0, so an audio kit plays from the memory the game's `ARAlloc` and ARQ requests
use. `sl_dolphin_sdk_set_exi_type` gives `EXIGetType` the type of a device a kit stands in for, such as the broadband
adapter ([AVE-TCP](#ave-tcp)). [Audio](audio.md#the-dolphin-sdk-kit) describes the AI, AR and DSP libraries.

The console's boot left a few SDK globals in low memory at fixed addresses: `__OSPhysicalMemSize`,
`__OSSimulatedMemSize`, `__OSBusClock` and `__OSCoreClock`, which `OS_BUS_CLOCK` and conversions such as
`OSTicksToMilliseconds` read. A host cannot place data at an address, so a port's headers declare them `extern`, or
weak where the headers define them in every unit, and the kit defines them. They hold the console's values until
`OSInit`, which derives the clocks from core os's time base and both sizes from main memory. Game code that reads low
memory through a literal address, such as `*(u32 *)0x800000F8`, reads the host's address, so its decompilation must
spell it through the SDK's name.

| Library | What the kit does |
|---|---|
| OS | Real, on the dolphin_os kit, with the SDK's heaps. The caches do nothing, contexts hold no registers, `OSLink` returns `FALSE`, `OSReport` logs, and `OSPanic` logs and stops the program. |
| DVD | Real, on the disc's mount. Opening a file the importer left out as not converted yet stops the program with the file's name; other missing names are logged once each. |
| CARD, VI, PAD | Real, on the card, vi and pad kits; `PADReset` and `PADRecalibrate` succeed and do nothing |
| AR, ARQ, AI | Real, on host memory and core audio's frames |
| DSP | Real mailboxes and task list, answered by the registered microcode |
| mtx | Real, in C, computing in the console's order |
| SI, EXI, GBA | No device answers a transfer; SI's probes report the pad kit's controllers, and `EXIGetType` finds no device unless the port set one |
| PPC | The processor's synchronization, which has nothing to do on the host |

GX is not in the kit, and neither are SDK libraries outside this table, such as AX. A seam that stands in for the
game's GX set-up takes GX's six render modes (`GXNtsc480IntDf` and the rest) from `sl_dolphin_sdk_render_mode` and
adjusts one as `GXAdjustForOverscan` does with `sl_dolphin_sdk_adjust_for_overscan`. `nm --defined-only` on the kit's
static library lists every SDK name it defines; its internal helpers start with `sl_dsdk_`. Adding an SDK function to
the kit is a minor change. A layout in `layouts.h` mirrors the console's structure, so changing one is a major change;
before 1.0 any minor release may do either, and the changelog says so.

#### Checking the layouts

The kit reads and writes some of the SDK's structures the game passes, such as `DVDFileInfo` and `CARDStat`.
`sonar/kit/dolphin_sdk/layouts.h` declares their host layouts, in the SDK's field order with pointers at the host's
width. A port includes `sonar/kit/dolphin_sdk/layout_check.h` in one C unit of its tests, after its decompilation's
SDK headers, and a structure laid out otherwise fails to build that unit. `SL_DOLPHIN_SDK_CHECK_NO_OS` and its like
for DVD, CARD, VI, PAD, AR and DSP skip a library the port's headers lack.

### emu64

`sonar::kit_emu64` serves the emu64 layer, which draws the N64's display lists (its `Gfx` commands) through GX. The
game keeps emu64, and the port's seam file calls the kit from emu64's entry points. The port widens `Gfx` so that its
second word holds a host pointer (`sonar/kit/emu64/gfx.h`).

`sl_emu64_static_range` names the executable's read-only and initialized data. Each list in it compiles once into the
renderer's models, which each tick records as instances, and `sl_emu64_written` tells the kit the game wrote static
data, so the programs that read it compile again. Lists the game builds each tick become short programs found again by
their command words; their draws are worked out on the CPU as frame meshes, as are static draws whose vertices emu64's
`set_position` moves in place. A list emu64 hands `GXCallDisplayList` is decoded as data through the port's memory map
(`sl_emu64_set_memory`). Its EFB copies to textures become the renderer's copies, and a list that does anything else is
refused whole.

`sl_emu64_task` records one of emu64's tasks into a frame. `sl_emu64_forget`, `sl_emu64_snap` and
`sl_emu64_snap_lights` pass the game's object lifetimes and jumps on to interpolation
([Ticks, frames and interpolation](time-and-frames.md#identity)), and `sl_emu64_get_stats` counts compiles and
refusals.

### JSystem

`sonar::kit_jsys` serves three of JSystem's classes, each through a seam file that substitutes the class's source and
keeps its arithmetic. `sonar/kit/jsys/j2d.h` serves `J2DGrafContext` and `J2DOrthoGraph`: the port, the orthographic
projection, and quads and lines, recorded as frame meshes since their vertices are the game's each frame. A quad that
covers the whole frame, a fade or a clear, is stretched to cover a wider display. `sonar/kit/jsys/font.h` serves
`JUTResFont`: glyphs in a row on one page in the same colors are recorded as one run, and each page's texture is made
once per content hash. `sonar/kit/jsys/display.h` serves `JFWDisplay`'s clear. A port makes one J2D object with
`sl_jsys_j2d_create` and ends every frame with `sl_jsys_j2d_end_frame`.

### JAudio

`sonar::kit_jaudio` renders the DSP microcode of JAudio's jaudio_NES on the host, and lays JAudio1's banks and wave
sets and jaudio_NES's audio ROM out again as host structures, for a port's importer or loader
([Audio](audio.md#the-jaudio-kit)).

### MusyX

`sonar::kit_musyx` is MusyX's hardware layer: the functions the rest of MusyX calls to drive the DSP, under MusyX's
names with C linkage, on core's voices, buses and ARAM. No command list is built and no microcode runs. The rest of
MusyX, its synthesizer, sequencer, streams, 3D sound and effects, is the game's, compiled as its decompilation has it.
A port leaves the layer's own units out of its build (`hardware.c`, `hw_dspctrl.c`, `hw_aramdma.c`, `hw_dolphin.c`,
`hw_volconv.c` and `dsp_import.c` in MusyX's names) and links the kit. `sonar/kit/musyx/musyx.h` lists the names the
kit defines and the ones it needs from the rest of MusyX.

Setting it up is optional: the game's `sndInit` calls `hwInit`, which sets the kit up with defaults and starts core
audio if the port has not ([Audio](audio.md#the-musyx-kit)). A game that allocates ARAM through the Dolphin SDK kit
gives the kit that ARAM, so MusyX's region and the game's are one memory, as on the console:

```c
sl_musyx_desc desc = {SL_SIZE(sl_musyx_desc)};
sl_dolphin_sdk_get_aram(&desc.aram, &desc.aram_size);
sl_result result = sl_musyx_init(&desc); /* before the game's sndInit */
```

The kit plays a stream's 16-bit PCM samples in the host's byte order, since a game's decoder writes them as values. A
game that fills its streams with the console's bytes, read from the disc as they are, sets
`SL_MUSYX_STREAMS_CONSOLE_ORDER`. ADPCM streams and every sample the synthesizer plays are bytes in the console's order
either way.

MusyX passes addresses in its `uaddr`, which the port declares as `uintptr_t`, as it declares the host64 pass's
address type ([The host64 pass](porting.md#the-host64-pass)). `hwSaveSample` takes a sample's bytes in it and gives
the sample's ARAM address back; the ARAM addresses the layer and the rest of MusyX pass each other after that are the
console's `u32`. `sonar/kit/musyx/layout_check.h` checks the port's MusyX declarations as the Dolphin SDK kit's does
([Checking the layouts](#checking-the-layouts)), with `SL_MUSYX_CHECK_NO_INTERFACE`, `SL_MUSYX_CHECK_NO_LAYER` or
`SL_MUSYX_CHECK_NO_SYNTH` for a group of records the port's headers lack.

#### A group's data on the host

A game hands `sndPushGroup` a group as it loaded it from the disc: a project, the samples, a sample directory and a
pool, big-endian. On the host the rest of MusyX reads them in the host's order, and reads the directory's entries at
`SynthSDirData`'s host size. `sl_musyx_group_to_host` makes the copies it reads, and the port's seam pushes them in
place of the console's:

```c
sl_musyx_group* group = NULL;
if (sl_musyx_group_to_host(proj, proj_size, gid, samp, sdir, sdir_size, pool, pool_size, &group) == SL_OK) {
    sndPushGroup(group->project, group->id, (void*)group->samples, group->sdir, group->pool);
    /* ... until sndPopGroup(group->id) has returned */
    sl_musyx_group_release(group);
}
```

The copies hold what the runtime reads: the pushed group's part of the project in the host's order, the directory's
entries at `sl_musyx_sdir_entry`'s size with their ADPCM information, and the pool laid out again with room for every
read the runtime makes past an entry's data, filled with what the console's runtime read there. The samples are not
copied, since the layer reads them in the console's order. The console's buffers are only read, so a buffer a game
checks by its CRC still checks. Each call makes copies of its own, which the runtime sees as a directory of its own; a
port that pushes one buffer more than once at a time can keep one copy per buffer. The call refuses data the runtime
would read past or never finish walking (`SL_ERROR_INVALID_ARGUMENT`), and data the host cannot read where the runtime
reads it, such as a field off its alignment (`SL_ERROR_UNSUPPORTED`).

#### The original layer's bugs

The kit keeps the layer's behavior, its bugs included, where a game could hear or see a difference. It changes a bug
only where the original read or wrote memory it did not own or left a value undefined. The kit's source cites each
bug by its number here; a port that wants one fixed asks for it here, so every game on the kit gets the same layer.

| # | Where, in MusyX's names | The original | The kit |
|---|---|---|---|
| 1 | `aramFreeStreamBuffer` | Its sweep of the free list drops kept entries, whose ARAM is never handed out again | Kept |
| 2 | `salBuildCommandList` | A voice whose envelope ends in the frame's loop gets message 0 twice | Kept |
| 3 | `salBuildCommandList` | A new voice of compression type 1, 2 or 3 keeps its block's last loop type | Kept |
| 4 | `salBuildCommandList` | A voice that does not loop ends one sample, or one ADPCM nibble, past its last | Kept |
| 5 | `CalcBusDPL2` | The rears' pan mixes a Pro Logic II table entry with the next stereo table entry | Kept |
| 6 | `hwGetPos`, `salBuildCommandList` | An unknown compression type gets a position, address and base never set | 0 |
| 7 | `salInitDspCtrl` | Two allocations go unchecked, and a failure leaks what it took | Checked; the leak is kept, as MusyX never frees that memory |
| 8 | `aramStoreData` | Its chunked upload runs through a callback no MusyX call sets | Left out |
| 9 | `SortVoices` | A studio's voices are sorted in a list of 64, which more voices overflow | A list of 256 |
| 10 | `hwInit` | A failure returns -1 with interrupts left disabled | Kept |
| 11 | `aramAllocateStreamBuffer` | Its room test wraps for a buffer larger than the room left, handing it out over the samples | Kept |
| 12 | `aramAllocateStreamBuffer` | Without an exact fit, it unlinks the best fit through the wrong entry, corrupting the free list | Kept |
| 13 | `salCalcVolume`, `hwSetVolume` | A NaN volume, a pan or surround pan past 0xBF0000, or a pan past 0x7FFFFF reads past its table | The table's last entry; a NaN volume still gives a NaN level |
| 14 | `aramStoreData` | It transfers a sample rounded up to 32 bytes, reading past its end | The rest of the block is zeros |
| 15 | `aramStoreData` | It never checks the room left, so samples can run into the stream buffers or past the ARAM | Kept; a transfer past the ARAM is counted and logged, not copied |
| 16 | `salBuildCommandList` | An overrun of the DSP's cycle budget sends message 1 to each voice dropped, even one just ended with message 0 | Kept |
| 17 | `salInitDspCtrl`, `hwSetVolume` | A voice's studio is never set, so a stream's first volume reads whatever the heap held | Studio 0 |

The kit also differs from the console apart from bugs:

- The frame runs in interrupt context with interrupts disabled throughout, so an ARAM transfer's callback raised
  during it runs after it, where the console ran it during the frame.
- The first active master studio is heard. Another studio's voices run and report to the synthesizer but are silent,
  its aux callbacks do not run, and studio inputs are not mixed.
- The interaural delay and MusyX's HRTF path are not played; a voice that asks for the delay keeps its pan's
  narrowing.
- Which of a voice's sends the DSP mixed is read from its mixer control as `HandleDepopVoice` reads it, since the
  microcode is not in the decompilation.
- A voice that does not loop ends at the start of the frame after the layer's own position passes the sample's
  length. Core stops it where its data ends, so in between it is silent and still active.
- `hwInit` reports 32000 Hz, as the layer did; the mix runs at the console's 32029 Hz.

### NewSyX

`sonar::kit_newsyx` is a complete, high-performance clean-room replacement for the MusyX 2.0 runtime (synthesizer,
macro VM, ADSR, MIDI/FX controllers, streams, studios, effects and bank parser), directly on `sonar::core` audio and
optional hardware auxiliary RAM (`sl_mem_aux_alloc`). Unlike `sonar::kit_musyx`, a port leaves all original MusyX
runtime units out of its build and links `sonar::kit_newsyx` instead.

NewSyX exports both MusyX's standard C-linkage functions (`sndInit`, `sndPushGroup`, `sndPopGroup`, `sndFX*`,
`sndStream*`, `sndSeq*`, `sndAuxCallback*`, etc.) and explicit `sl_newsyx_*` seam APIs (`sl_newsyx_push_group`,
`sl_newsyx_push_group_vfs`, `sl_newsyx_bind_samp_vfs`, `sl_newsyx_pop_group`, `sl_newsyx_fx_*`, etc.). It parses
console big-endian `.proj`/`.pool`/`.sdir` buffers directly without mutating them or requiring `sl_musyx_group_to_host`
copies, steps voices and macros purely on the 5 ms audio frame with O(1) idle skipping and dirty-only core updates,
streams PCM16/ADPCM buffers with zero extra copies, accelerates `sndAuxCallbackReverbHI` and `sndAuxCallbackChorus`
through core's native float effects with automatic silence dormancy bypass, and supports `SL_NEWSYX_NO_AUX`,
`SL_NEWSYX_USE_AUX_RAM`, and `max_voices`/`max_studios` caps in `sl_newsyx_desc` for constrained consoles.
`sonar/kit/newsyx/layout_check.h` verifies the game's public MusyX ABI structs at compile time.

### Ninja

`sonar::kit_ninja` serves Sega's Ninja library and Ginja, its GameCube port, for any game that carries them. It reads
their data from the console's bytes and draws their chunk models, Ginja models and the 2D around them on core, with no
GX call: what Ninja and Ginja set on GX is read as data. The game keeps its Ninja and Ginja code above the draw, and
the port's seam files hand the kit what Ginja handed GX. `sonar/kit/ninja/ninja.h` documents each call; this section
gives the order a port uses them in.

The port's importer reads and converts the data. `sl_ninja_find_chunk` walks a resource's chunks,
`sl_ninja_chunk_list_to_host` puts a vertex or polygon chunk list's big-endian words in the host's order, and
`sl_ninja_pof0_read` and `sl_ninja_pof0_write` read and write the POF0 relocation tables after chunks.
`sl_ninja_gvr_parse`, `sl_ninja_gvm_parse` and `sl_ninja_gvpl_parse` read GVR textures, GVM directories and GVPL
palettes for the GX format module's texture cache. Object trees are read through an `sl_ninja_source`, a callback that
serves the bytes at a 32-bit console address.

A tree compiles once into one core model: `sl_ninja_compile_chunk` runs its chunk models as Ninja's draw runs them,
vertex cache included, and `sl_ninja_compile_ginja` follows each draw of its Ginja models once. A vertex one node wrote
stays in that node's space, so a pose is the nodes' matrices and nothing more, and a vertex that several weighted
writes sum is drawn by core's mesh terms as the console's same sum. `SL_NINJA_COMPILE_ALL_NODES` compiles hidden nodes
too, for a game that hides nodes frame by frame. `sl_ninja_model_write` writes a compiled model as bytes an importer
keeps, the same on every host, and `sl_ninja_model_read` makes it again at load; bytes of another compile version
return `SL_ERROR_VERSION_MISMATCH`, and the importer compiles again. An `sl_ninja_bindings` table then finds a model by
the address the game loaded its bytes at (`sl_ninja_bindings_bind`, `sl_ninja_bindings_find`), so a draw never reads
the bytes, and `sl_ninja_bindings_unbind` unbinds a range of memory the game frees or reloads.

Each thread that records frames has one `sl_ninja_draw` (`sl_ninja_draw_create`). The port calls
`sl_ninja_draw_advance` once a frame, then `sl_ninja_draw_chunk` or `sl_ninja_draw_ginja` for each model Ginja draws,
with the nodes' eye-space matrices, the view matrix, the texture list the game bound, the lights, the render flags and
the state the previous draw left (`sl_ninja_draw_state`). Each draw records one instance and returns the state it
leaves for the next. What the game changes about a model without changing what the compile read, the seam keeps as a
value and passes in the draw's desc: the nodes the game's walk drew (`drawn_nodes`), texture scrolls and writes
(`uv_offsets`, `texture_writes`), the bytes it writes in a model's polygon lists, such as a material's colours or a
strip's flags (`list_writes`, each byte the draw cannot follow counted in `unfollowed_writes`), a looping motion's
frame (`motion_frame`), so a wrap does not blend backward, GX's swap tables (`swapped`), and the TEV and indirect
stages the game sets around a draw (`SL_NINJA_DRAW_EXTRA_STAGES`, `indirects`). A model that blends several models'
vertices, such as a character's proportions, or one of Ninja's shape motions, is drawn as a morph on the GPU
(`sl_ninja_morph_create`, `sl_ninja_shape_create`).

`sonar/kit/ninja/screen.h` records the 2D a game draws straight to GX around Ninja: sprites, fades, windows, text and
lines. The port's seam substitutes the game's screen draws and passes `sl_ninja_screen_draw` the vertices, the
primitive and an `sl_ninja_screen_state` kept from the game's own state calls. Draws batch into frame meshes that pair
with the last frame's by what they draw, so menus slide and fade between ticks. A quad that covers the frame stretches
across a wider display, and the rest scales with the UI, centered unless the state's `anchor` or kind says otherwise
(`SL_NINJA_SCREEN_OVER_SCENE`, `SL_NINJA_SCREEN_EDGES`). A backdrop (`SL_NINJA_SCREEN_BACKDROP`), the art behind a
menu or a loading screen, keeps its shape at the frame's height on any display, never scaled with the UI; on a wider
display its kind fills the columns past the frame's sides with copies a frame's width over (`_REPEATED`, a pattern
that tiles), with copies mirrored about the frame's sides (`_MIRRORED`, a picture that does not tile), or with its
edges on the frame's sides swept outward (`_HELD`, a plate of one colour at its edges, or a logo's), through the
game's projection, orthographic or perspective, at each vertex's depth; the 4:3 frame draws as before.
`sl_ninja_screen_draw_world` draws the 3D a game writes with `GXBegin` each frame, such as trails, into the scene view.
The port calls `sl_ninja_screen_flush` before it records by other means and `sl_ninja_screen_end_frame` once a frame.

The kit counts what it draws otherwise than the console, in each draw's result, `sl_ninja_model_get_counts` and
`sl_ninja_screen_get_stats`: a section whose texture is missing is not drawn, a Ginja record whose state no earlier
record set takes GXInit's state, and a vertex a compile cannot put on the GPU is summed on the CPU. The compiles have
compiled one game's models and the screen draws have drawn its boot to the title, but the model draws have run only on
models built to the console's layout, and nothing has been compared with the console's frames.

### AVE-TCP

`sonar::kit_avetcp` is AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter, on core's network
([Networking](networking.md)): its TCP and UDP sockets, name lookups and set-up, under AVE-TCP's names with C linkage.
The host's sockets carry the game's connections; no packet is built and no adapter driven. The game's own protocol and
sessions are the game's. A port leaves the stack's units out of its build and links the kit.
`sonar/kit/avetcp/avetcp.h` lists the names and what each does on core.

A port sets the kit up before the game's `avetcp_init`, and tells the SDK kit that the adapter is there, since the
game asks EXI for it before it starts the stack:

```c
sl_avetcp_desc desc = {SL_SIZE(sl_avetcp_desc)}; /* desc.net: how to start core's network, if the port has not */
const uint32_t adapter = 0x04020200u;            /* EXI's type of the broadband adapter */
const uint32_t none = 0xFFFFFFFFu;               /* and of no adapter */
sl_result result = sl_avetcp_init(&desc);
sl_dolphin_sdk_set_exi_type(0, 2, result == SL_OK ? &adapter : &none);
```

`sl_avetcp_init` returns `SL_ERROR_UNSUPPORTED` on a host without sockets and in deterministic mode, and the game then
goes on as on a console without an adapter. `sl_avetcp_shutdown` ends what the game's `avetcp_init` made, if
`avetcp_term` did not, and stops core's network if the kit started it. `sl_avetcp_get_stats` counts what the kit did
otherwise than the console.

The kit runs the stack's thread as a game thread in core os, and the game's completions and receive functions run
on it, as they ran on the console's dispatch thread. A call with no completion function waits for its result.

`sonar/kit/avetcp/layouts.h` has the records the game and the kit share, with the host's pointers.
`sonar/kit/avetcp/layout_check.h` checks a port's declarations against them as the Dolphin SDK kit's does, with
`SL_AVETCP_CHECK_NO_UDP` and its like skipping a header group the port lacks, and `SL_AVETCP_SAME_SIZE` and
`SL_AVETCP_SAME_FIELD` for a decompilation with other names. AVE-TCP's `uaddr` must hold a host pointer, so the port
declares it as `uintptr_t` and `saddr` as `intptr_t`.

Addresses are in the console's memory order, which is network order: a 32-bit address the game passes or the kit
writes as a number holds the address's bytes as the console's memory held them, which on a little-endian host is not
the number the console saw. Ports and lengths are numbers.

#### What differs from the console

- The host's TCP runs the connection: its windows, retransmits and timeouts. A send completes when the kit's ring has
  its bytes, as the console's did, and `tcp_stat`'s free room is the ring's. Completions run when the host's sockets
  are ready, not on the console's timers.
- DHCP gives the host's own IPv4 address with an all-ones mask, or returns 1, the console's "no answer", when the host
  has none. The gateway and DNS servers are 0, and the lease never ends. ARP, the interface, the loopback and the
  routes check their arguments and do nothing.
- Names go to the host's resolver, through `sonar.net.hosts` first, not to the servers DHCP or the game gave.
- `tcp_bind` checks only against bound TCBs, a send on a TCB still connecting returns -4, `tcp_delete` frees its TCB
  at once after one try at sending its ring, and a listening TCP socket is left out.
- A UDP socket's event function is told 0xFF when it closes and 0x80 when the host cannot reach a destination.
- PPP, PPPoE and the modem are left out (`ppp_init` returns -1, so a game's PPPoE path stops at once), and so are
  `dns_get_addr`'s call back mode (-2), IPv6 interface set-up and the stack's ICMP events. Each such call is counted.
- `dns_close` checks its index, where the console's read one entry past its table.
- `avetcp_term` from a completion on the stack's thread returns -1, and a call that waits, made there, never
  returns.

The kit is tested on the host's loopback with the game's call patterns, not against a game's server.

## Formats

The format modules read console data. They rest on base, and `fmt_gx` and `fmt_sfd` on core too, never on a kit, so a
port's importer and tools use them as kits and seam files do.

The GX format, `sonar::fmt_gx`, decodes textures in every GX encoding and display lists into vertices and register
writes, welds decoded draws into indexed meshes, and turns the BP and XF register state a list writes into a classic
material or a copy. Its headers under `sonar/fmt/gx/` are `texture.h`, `display_list.h`, `mesh.h`, `material.h`,
`copy.h`, `texture_cache.h`, `projection.h`, `light.h` and `fog.h`, the last three the SDK's arithmetic for seams
that keep the game's view, lights and fog. Its texture cache makes the renderer's textures from GX texture data once
per content hash ([GX data in kits](rendering.md#gx-data-in-kits)).

The disc format, `sonar/fmt/disc/disc.h`, reads a GameCube image (GCM, often named `.iso`) through a read callback,
so the image can be a host file, a mounted file or memory. It recognizes Wii images and compressed formats such as
RVZ, but cannot read them.

The card format, `sonar/fmt/card/card.h`, reads and writes whole card images and the GCI, GCS and SAV files that carry
one card file, so saves move between the save store, Dolphin and the console's save tools.

The PRS format, `sonar/fmt/prs/prs.h`, decodes and encodes the LZ77 compression Sega's games keep most of their files
in. A decode allocates nothing, checks every copy against the output's start and stops at the stream's end marker, so
`sl_prs_decoded_size` also gives a stream's own size when padding follows it. The encoder writes the console's format,
not Sega's encoder's bytes, so an importer that checks a converted file checks its decoded bytes.

The AFS format, `sonar/fmt/afs/afs.h`, reads and writes CRI's archives of files read by index. CRI's reader finds a
member by counting sectors from the first, so it reads an archive right only when the members are packed:
`sl_afs_read` says whether they are, and `sl_afs_write` always packs them. `sl_afs_read` also says where the name
table lies (`sl_afs_names`), so an importer that writes an archive again with the first member's offset and the name
table it read gets the disc's bytes back.

The Sofdec format, `sonar/fmt/sfd/sfd.h`, decodes CRI Sofdec (`.sfd`) MPEG-1 movie streams and playlists directly from
core's virtual file system into RGBA8888 or RGB565 frames.

[File formats](file-formats.md) describes the files sonarlib itself writes.
