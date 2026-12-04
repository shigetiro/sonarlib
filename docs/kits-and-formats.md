# Kits and formats

Kits and format modules are the parts of sonarlib that know the console's libraries and data. A kit stands in for one
of the console's libraries where it meets the hardware, a Dolphin SDK library or a middleware such as JSystem, on
sonarlib's native modules. A format module reads the console's data: GX's textures, display lists and materials, disc
images, and memory cards. This page says what each kit and format is for, so you can choose what a port links, and
gives the rules a port follows when it calls them. [Building and packaging](building.md#the-targets) lists every
target, and [Porting a game](porting.md) shows where kits fit in a port.

## Where kits fit

A port compiles the game's code for the host and replaces what talked to the hardware at seams. For drawing there are
two kinds:

- **Kits** replace the hardware-facing functions of the game's middleware. The port's seam file, which substitutes the
  middleware's source file, keeps the middleware's arithmetic and members and hands the kit what GX was handed.
- **Seam files** replace the game's own files that call GX directly: the port substitutes files of its own.

Both draw with sonarlib's own renderer, `sonar/render.h`, directly or through a kit
([Rendering](rendering.md#seams-kits-and-the-renderer)). sonarlib is a native library, not a layer that translates,
emulates or interprets GX. For a kit, that means:

- **What the middleware draws from is compiled once.** A kit compiles what its middleware draws from, such as emu64's
  display lists, into the renderer's models, textures and materials once, and each tick records instances of them
  ([Models and instances](rendering.md#models-and-instances)). Data in the game's files is converted at import, by
  the port's importer. The executable's own data and the lists the game builds are compiled when first used, and
  found again by their content. Geometry the game makes anew each tick has nothing to compile, such as J2D's quads or
  the vertices the game writes into a list it builds: a kit records it as a frame mesh with its draw
  ([Frame meshes and particles](rendering.md#frame-meshes-and-particles)).
- **GX lists the game builds are data.** A display list the game builds while it runs, for `GXCallDisplayList`, is
  decoded by the stateless decoder in the GX format module, and what it asks for is recorded as the renderer's own
  operation: an EFB copy becomes the renderer's copy ([Copies](rendering.md#copies)). Nothing is replayed as console
  commands.
- **Each GX material compiles into shaders of its own.** A kit describes its middleware's TEV stages and pixel state
  as a classic material, which the GPU sink compiles into native shaders for that material alone
  ([Classic materials](rendering.md#classic-materials)). By design a material is never interpreted on the GPU. As
  built, a general shader that runs any material's stages at every pixel still draws a material in some cases
  ([How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it)). It is an interpreter, which goes against the
  library's design: a temporary fallback, planned for removal, that a port must not rely on.

The Dolphin SDK's other libraries are a different case. Their calls are the same in every game, so one kit,
`sonar::kit_dolphin_sdk`, defines the SDK's OS, VI, PAD, CARD, DVD, AR, AI and DSP functions, and the rest listed
below, once, under the SDK's own names with C linkage, on sonarlib's native modules. A port links it and defines none
of them, and game code that calls them stays as the decompilation has it. The kit is a thin glue for those calls, not
an emulation of the console's hardware, and GX is not in it ([The Dolphin SDK kit](#the-dolphin-sdk-kit)).

The GX front end under `sonar/dev/` is development scaffolding, a test reference and an aid when bringing a system up:
no core module, kit or format uses it, a player's build never links it, and a port does not link it even to boot
([Testing a port](testing.md)).

## Rules for kits

### Kits are called from seams

A port calls kits only from its own files: the seam files it substitutes for the middleware's or the game's, and its
start-up. The game's code calls no kit and no `sl_` function. It keeps calling the SDK's functions by their own names,
which the Dolphin SDK kit defines, and its MusyX keeps calling the MusyX hardware layer's, which the MusyX kit
defines.

The `sl-seam-audit` host tool ([The host tools](building.md#the-host-tools)) checks a port's build against its seam
policy. The policy names categories, such as GX, by their names' prefixes and their headers, and lists the files
allowed to use each; the tool scans every translation unit in the compile commands and reports each file that uses a
category without being listed for it.

### Kits keep the library's names and meanings

A kit keeps the meanings of the library it stands in for, so a seam passes values straight through:

- Each kit function stands for a function of the library, and its comment names it: `sl_vi_init` is `VIInit`, and
  `sl_pad_read` is `PADRead`.
- Constants keep the library's values: `SL_VI_TV_PAL` is `VI_PAL`, `SL_PAD_ERR_NO_CONTROLLER` is
  `PAD_ERR_NO_CONTROLLER`.
- Results keep the library's codes, values included: the card kit returns the card library's.
- Structures keep the console's layout: `sl_pad_status` is `PADStatus` field for field, and the dolphin_os kit works
  on the game's own `OSMessageQueue`, at the game's address.

The Dolphin SDK and MusyX kits go one step further and define their library's functions under the library's own
names.

### Lifetimes

A kit that stands in for a library the process has one of starts with `sl_<kit>_init(desc)` and stops with
`sl_<kit>_shutdown()`: the vi, pad, card, Dolphin SDK and MusyX kits, and the JAudio kit's DSP renderer. A second init
returns `SL_ERROR_ALREADY_INITIALIZED` until shutdown, except `sl_pad_init`, which repeats as `PADInit` did. The MusyX
kit's init is optional, since the game's `hwInit` sets it up with every default. The dolphin_os kit has no init: it
binds each SDK object to a core os object as the game initializes it, and `sl_dolphin_os_reset` forgets every binding
for a port that stops core os and starts it again.

A kit for a middleware with objects of its own makes one with `_create` and frees it with `_destroy`:
`sl_emu64_create` and `sl_jsys_j2d_create`. Both make renderer resources, so they are made after the render module
starts and destroyed before it stops.

### Dependencies

Kits rest on core, and some on the format modules. Only the Dolphin SDK kit rests on other kits, the SDK library kits
below, and no kit rests on it.

## Choosing what to link

| The game uses | Link | Main header |
|---|---|---|
| The Dolphin SDK's OS, VI, PAD, CARD, DVD, AR, AI, DSP or matrix functions | `sonar::kit_dolphin_sdk`, which brings the dolphin_os, vi, pad and card kits | `sonar/kit/dolphin_sdk/dolphin_sdk.h` |
| emu64, which draws the N64's display lists through GX | `sonar::kit_emu64` | `sonar/kit/emu64/emu64.h` |
| JSystem's J2D, `JUTResFont` or `JFWDisplay` | `sonar::kit_jsys` | `sonar/kit/jsys/j2d.h` |
| JAudio's DSP microcode, JAudio1's banks and wave sets, or jaudio_NES's audio ROM | `sonar::kit_jaudio` | `sonar/kit/jaudio/dsp.h` |
| MusyX, whose hardware layer the kit replaces | `sonar::kit_musyx` | `sonar/kit/musyx/musyx.h` |
| Sega's Ninja library or Ginja: resources, GVR and GVM textures, object trees, chunk models, Ginja models, and the 2D drawn straight to GX around them | `sonar::kit_ninja` | `sonar/kit/ninja/ninja.h` |
| AVE-TCP, the broadband adapter's TCP/IP stack: its sockets, name lookups and set-up | `sonar::kit_avetcp` | `sonar/kit/avetcp/avetcp.h` |
| GX in its own files, which the port's seam files replace | `sonar::fmt_gx`, for GX data and textures | `sonar/fmt/gx/texture.h` and the others |
| A disc image, in the port's build or its importer | `sonar::fmt_disc` | `sonar/fmt/disc/disc.h` |
| Memory card images and GCI files, apart from the card kit | `sonar::fmt_card` | `sonar/fmt/card/card.h` |
| Sega's PRS compression, in the port's importer or seam files | `sonar::fmt_prs` | `sonar/fmt/prs/prs.h` |
| CRI's AFS archives, in the port's importer | `sonar::fmt_afs` | `sonar/fmt/afs/afs.h` |

`sonar::sonar` holds every stable module, the kits and formats included, but not the AVE-TCP, Dolphin SDK and MusyX
kits, which are always static libraries and are linked beside it:

```cmake
target_link_libraries(my_port PRIVATE sonar::sonar sonar::kit_dolphin_sdk sonar::kit_musyx sonar::kit_avetcp)
```

## Kits

| Kit | Target | Headers | Stands in for |
|---|---|---|---|
| dolphin_os | `sonar::kit_dolphin_os` | `sonar/kit/dolphin_os/dolphin_os.h` | The SDK's OS objects, on core os |
| vi | `sonar::kit_vi` | `sonar/kit/vi/vi.h` | The SDK's VI library, on the runtime's retrace clock |
| pad | `sonar::kit_pad` | `sonar/kit/pad/pad.h` | The SDK's PAD library, on input |
| card | `sonar::kit_card` | `sonar/kit/card/card.h`, `store.h` | The SDK's CARD library, on the save store |
| dolphin_sdk | `sonar::kit_dolphin_sdk` | `sonar/kit/dolphin_sdk/dolphin_sdk.h`, `layouts.h`, `layout_check.h` | The SDK's functions under their own names |
| emu64 | `sonar::kit_emu64` | `sonar/kit/emu64/emu64.h`, `gfx.h` | emu64's display-list processor |
| jsys | `sonar::kit_jsys` | `sonar/kit/jsys/j2d.h`, `font.h`, `display.h` | JSystem's J2D, `JUTResFont` and `JFWDisplay`'s clear |
| jaudio | `sonar::kit_jaudio` | `sonar/kit/jaudio/dsp.h`, `jaudio1.h`, `nas_rom.h` | JAudio's DSP microcode and its data layouts |
| musyx | `sonar::kit_musyx` | `sonar/kit/musyx/musyx.h`, `layouts.h`, `layout_check.h` | MusyX's hardware layer under its own names, on core audio |
| ninja | `sonar::kit_ninja` | `sonar/kit/ninja/ninja.h`, `screen.h` | Sega's Ninja library and Ginja: their resources, textures and object trees, chunk and Ginja models compiled and drawn on core, and the screen's 2D draws |
| avetcp | `sonar::kit_avetcp` | `sonar/kit/avetcp/avetcp.h`, `layouts.h`, `layout_check.h` | AVE-TCP's sockets, name lookups and set-up under its own names, on core's network |

### The SDK library kits

These four kits put the SDK's libraries on sonarlib's modules. A port reaches them through the Dolphin SDK kit, and
calls one itself only to set it up in a way the SDK's init cannot, as below.

- **dolphin_os** binds the SDK's message queues, threads, mutexes, conditions and alarms to core os objects, and gives
  the interrupt state, the time base, main memory and its arena, the sound and progressive modes, and reset. Each
  object is the game's own struct at the game's address, and the kit declares its layout on the host
  (`sl_dolphin_os_message_queue` for `OSMessageQueue`). Threads are the exception: the kit keeps a thread's state with
  its binding and never reads or writes the game's `OSThread`. [Threads, time and memory](threads-and-memory.md)
  describes core os.
- **vi** runs the SDK's retrace on the runtime's retrace clock: the retrace count and waits, and the pre- and
  post-retrace callbacks, which run in interrupt context with os. A frame buffer or black that the game sets is latched
  at `VIFlush` and takes effect at the next retrace, as on the console. It presents nothing, since frames go through
  the renderer; the kit reports it for a port's presenter
  ([The retrace clock](time-and-frames.md#the-retrace-clock)).
- **pad** reads input's ports 0 to 3 as the SDK's four channels, as `PADStatus` in the SDK's analog mode 3, from the
  retrace view or the tick view, and drives the motors through input's rumble
  ([The SDK's PAD calls](windows-and-input.md#the-sdks-pad-calls)).
- **card** is a virtual memory card in two slots, with the card library's semantics and results. Every change reaches
  the save store before the call returns, one save per card file in the GCI layout, so exporting a file is a copy.
  Views let the game read and write its files in the host's layout while the card keeps the console's bytes.
  `sonar/kit/card/store.h` reads and changes a store's cards outside a running game, for tools such as `sl-card`
  ([Files and saves](files-and-saves.md)).

The Dolphin SDK kit's `VIInit` and `CARDInit` use the vi and card kits as the port left them when the port started
them first, so a port that needs card views starts the card kit itself before the game's `CARDInit`. The pad kit is
set up through `sl_dolphin_sdk_desc.pad_tick_view` instead, since `PADInit` would replace a port's own
`sl_pad_init`.

### The Dolphin SDK kit

The Dolphin SDK kit, `sonar::kit_dolphin_sdk`, defines the SDK's functions under their own names with C linkage, on
the kits above and on core. The SDK's names are the SDK's interface, not sonarlib's API: no sonarlib header declares
them. The game's code declares them through its decompilation's own SDK headers. The kit's only `sl_` API is its
set-up, in `sonar/kit/dolphin_sdk/dolphin_sdk.h`:

```c
sl_dolphin_sdk_desc desc = {SL_SIZE(sl_dolphin_sdk_desc)};
desc.tv_format = SL_VI_TV_NTSC;
desc.pad_tick_view = 1; /* the game reads its pads once a frame */
sl_result result = sl_dolphin_sdk_init(&desc); /* once, before the game's OSInit */
```

| Field | Default (0 or NULL) | What it sets |
|---|---|---|
| `main_memory_size` | the console's 24 MB | the main memory `OSInit` creates, 24 to 64 MB |
| `aram_size` | the console's 16 MB | the ARAM `ARInit` allocates, up to 16 MB |
| `disc` | `game:` | the mount `DVDInit` lists as the disc, a package or an extracted disc |
| `tv_format` | NTSC | what `VIInit` starts the vi kit with, `SL_VI_TV_*` |
| `pad_tick_view` | the retrace view | which input view `PADRead` reads |

The SDK's own init functions start the kits they stand on: `OSInit` creates main memory, and `VIInit`, `PADInit` and
`CARDInit` start the vi, pad and card kits. `sl_dolphin_sdk_shutdown` stops what they started.
`sl_dolphin_sdk_set_dsp` registers the DSP microcode that answers the DSP library's mailboxes; with none, the DSP takes
no task and sends no mail. `sl_dolphin_sdk_get_aram` hands out ARAM's host memory, which AR's and ARQ's addresses
index from 0, so a kit for audio middleware plays from the memory the game's `ARAlloc` and ARQ requests use.
`sl_dolphin_sdk_set_exi_type` gives `EXIGetType` a device's type, for a device a kit stands in for, such as the
broadband adapter the AVE-TCP kit replaces ([AVE-TCP](#ave-tcp)); no device answers a transfer either way.
[Audio](audio.md#the-dolphin-sdk-kit) describes the AI, AR and DSP libraries.

The console's boot left a few of the SDK's globals in low memory, at fixed addresses where the SDK's headers declare
them: `__OSPhysicalMemSize`, `__OSSimulatedMemSize`, `__OSBusClock` and `__OSCoreClock`, which `OS_BUS_CLOCK` and the
SDK's tick conversions such as `OSTicksToMilliseconds` read. A host cannot place data at an address, so a port's
headers declare them `extern`, or weak where the headers define them in every unit, and the kit defines them. They hold
the console's values, 24 MB, 162 MHz and 486 MHz, until `OSInit`, which sets the bus clock to four times core os's time
base, the core clock to three times the bus clock as on the console, and both sizes to the main memory's. The other
globals the SDK kept there, its threads, the TV mode and the device code, are the kit's own and are not defined: a
game that reads one through its address reads what the port's headers give it. Game code that reads low memory
through a literal address, such as `*(u32 *)0x800000F8`, reads the host's address, not the kit's: its decompilation
spells it through the SDK's name instead.

#### What it covers

The kit has one source file per SDK library. Each begins with a comment that says what is real in that library, and
each function in it follows a comment with the SDK's prototype. In outline:

| Library | What it does |
|---|---|
| OS, os_alloc | Real, on the dolphin_os kit: queues, threads, mutexes, alarms, interrupts, time, the arena, the SDK's heaps and their blocks' sizes (under AddressSanitizer, poisoned outside the blocks the game asked for) and its clocks and memory sizes in low memory. Partial where the host has nothing to do: the caches do nothing, contexts hold no registers, `OSLink` links nothing and returns `FALSE`, `OSReport` writes to the log, and `OSPanic` logs and stops the program. |
| DVD | Real, on the files of the disc's mount. A path the mount does not have is logged once for a name, up to 256 names: an error that stops the program, as `OSPanic` does, for a file the package's importer recorded as not converted yet; an error and a failed open for one it recorded as asked for ahead of its use; a line with the reason for one it recorded as of no use to the port; a warning for any other. |
| CARD | Real, on the card kit |
| VI | Real, on the vi kit |
| PAD | Real, on the pad kit; `PADReset` and `PADRecalibrate` succeed and do nothing |
| AR, ARQ | Real, on host memory |
| AI | Real, on core audio's frames |
| DSP | Real mailboxes and task list, answered by the registered microcode |
| mtx | Real, in C, computing in the console's order |
| SI | Probes report the pad kit's controllers; no device answers a transfer |
| EXI | No device answers on any channel. `EXIGetType` finds none, as on a console without a modem or a broadband adapter, unless the port set a type (`sl_dolphin_sdk_set_exi_type`) |
| GBA | No Game Boy Advance on any channel |
| PPC | The processor's synchronization, which has nothing to do on the host |

GX is not in the kit, and neither are SDK libraries outside this table, such as AX. The exact list of functions is the
library's own: `nm --defined-only` on the kit's static library prints every SDK name it defines, beside its internal
helpers, which start with `sl_dsdk_`.

#### Checking the layouts

The kit reads and writes some of the SDK's structures the game passes, such as `DVDFileInfo` and `CARDStat`.
`sonar/kit/dolphin_sdk/layouts.h` declares their host layouts, in the SDK's field order with pointers at the host's
width. A port checks that its decompilation's SDK headers lay them out the same by including
`sonar/kit/dolphin_sdk/layout_check.h` in one C unit of its tests, after those headers. A structure laid out otherwise
fails to build that unit. A port defines `SL_DOLPHIN_SDK_CHECK_NO_OS` and its like for a library its SDK headers lack:
OS, DVD, CARD, VI, PAD, AR or DSP. sonarlib's own tests do not compile `layout_check.h`.

#### Its own versioning

The Dolphin SDK kit is a static library in every build, the shared one too, so `libsonar` does not hold it and its
SDK-named functions and `sl_dolphin_sdk_*` take no `SL_API`. The binary interface check covers `libsonar` alone, not
this kit. Its promise follows the library's version all the same:

- An SDK function added to the kit is a minor change.
- A layout in `layouts.h` mirrors the console's structure, so changing or removing one is a major change.

Before 1.0, as for the rest of the library, any minor release may change either, and the changelog says so.

### emu64

The emu64 kit, `sonar::kit_emu64`, serves the emu64 layer, which draws the N64's display lists (its `Gfx` commands)
through GX. The game keeps emu64, and the port's seam file calls the kit from emu64's entry points. The port widens
`Gfx` so that its second word holds a host pointer (`sonar/kit/emu64/gfx.h`).

- **Static lists compile once.** `sl_emu64_static_range` names the executable's read-only and initialized data, and
  each list in it compiles once into a program and the renderer's models, which each tick records as instances. A
  draw whose vertices emu64's `set_position` moves in place is worked out on the CPU instead, as below.
  `sl_emu64_written` tells the kit the game wrote static data, and the programs that read it compile again.
- **Lists the game builds** each tick become short programs, kept by their command words and found again by them.
  Their vertices are read as each tick replays them, and their draws are worked out on the CPU and recorded as frame
  meshes.
- **GX lists.** A list emu64 hands `GXCallDisplayList` is decoded as data by the GX format module. Its EFB copies to
  textures become the renderer's copies; a list that does anything else is refused whole. The kit reads such lists
  through the port's memory map, `sl_emu64_set_memory`, and refuses all of them until it is set.

`sl_emu64_task` records one of emu64's tasks into a frame. `sl_emu64_forget`, `sl_emu64_snap` and
`sl_emu64_snap_lights` pass the game's object lifetimes and jumps on to interpolation
([Ticks, frames and interpolation](time-and-frames.md#identity)), and `sl_emu64_get_stats` counts compiles, holes and
refusals.

### JSystem

The JSystem kit, `sonar::kit_jsys`, serves three of JSystem's classes. Each port seam file that substitutes one keeps
its arithmetic and members and hands the kit what GX was handed:

- **J2D** (`sonar/kit/jsys/j2d.h`), for `J2DGrafContext` and `J2DOrthoGraph`: the port, the orthographic projection,
  and quads and lines. Their vertices are the game's each frame, so each quad or set of lines is recorded as a view
  of its own and a frame mesh, its vertices transformed on the CPU, in one of two materials of the kit's own. A quad
  that covers the whole frame, a fade or a clear, is stretched to cover a wider display.
- **Fonts** (`sonar/kit/jsys/font.h`), for `JUTResFont`: glyphs one after another on one page, in the same colors
  under the same port, are recorded as one run, a single frame mesh and draw. Each page's texture is made once per
  content hash, through the GX format module's texture cache.
- **The display's clear** (`sonar/kit/jsys/display.h`), for `JFWDisplay`: `sl_jsys_display_clear` records the clear
  of the frame as a view with no draws.

A port makes one J2D object with `sl_jsys_j2d_create` and ends every frame with `sl_jsys_j2d_end_frame`.

### JAudio

The JAudio kit, `sonar::kit_jaudio`, renders the DSP microcode of JAudio's jaudio_NES on the host, and lays JAudio1's
banks and wave sets and jaudio_NES's audio ROM out again as the host's structures, for the port's importer or its
loader. [Audio](audio.md#the-jaudio-kit) describes it.

### MusyX

The MusyX kit, `sonar::kit_musyx`, is MusyX's hardware layer: the functions the rest of MusyX calls to drive the DSP,
under MusyX's names with C linkage, on core's voices, buses and ARAM. No command list is built and no microcode runs.
The rest of MusyX, its synthesizer, sequencer, streams, 3D sound and effects, is the game's, compiled as its
decompilation has it. A port leaves the layer's own units out of its build, `hardware.c`, `hw_dspctrl.c`,
`hw_aramdma.c`, `hw_dolphin.c`, `hw_volconv.c` and `dsp_import.c` in MusyX's names, and links the kit. As with the
Dolphin SDK kit, MusyX's names are MusyX's interface, declared by the port's MusyX headers and not by sonarlib's, and
the kit is a static library in every build, the shared one too, whose functions carry no `SL_API`.
`sonar/kit/musyx/musyx.h` lists the names it defines and the ones it needs from the rest of MusyX.

Setting it up is optional. The game's `sndInit` calls `hwInit`, which sets the kit up with every default and starts
core audio if the port has not ([Audio](audio.md#the-musyx-kit)). A port whose game allocates ARAM through the Dolphin
SDK kit gives the kit that ARAM, so MusyX's region and the game's are one memory, as on the console:

```c
sl_musyx_desc desc = {SL_SIZE(sl_musyx_desc)};
sl_dolphin_sdk_get_aram(&desc.aram, &desc.aram_size);
sl_result result = sl_musyx_init(&desc); /* before the game's sndInit */
```

| Field | Default (0 or NULL) | What it sets |
|---|---|---|
| `aram` | the kit's own, zeroed | the ARAM the layer's addresses index from 0 |
| `aram_size` | the console's 16 MB, with the kit's own ARAM | its bytes, at most 16 MB |
| `aram_base` | 0x4000, the first address the SDK lets a game allocate | where MusyX's ARAM starts, which `ARGetBaseAddress` gave the layer: a multiple of 32, with the layer's 1280-byte zero buffer there |
| `flags` | none | `SL_MUSYX_STREAMS_CONSOLE_ORDER`: the game fills its 16-bit PCM streams with the console's bytes, as a disc holds them |

A stream's samples are the game's own. Its update callback writes them into the stream's buffer in main memory, which
`sndStreamAllocEx` took, and the layer copies them to ARAM as they are. A game's code that writes them as 16-bit
values, a decoder's output, writes them in the host's byte order, so the kit plays a 16-bit PCM stream in the host's
order. A game that fills its streams with the console's bytes, read from a disc as they are, sets
`SL_MUSYX_STREAMS_CONSOLE_ORDER`. ADPCM streams and every sample the synthesizer plays are bytes, in the console's
order either way. The kit knows a stream's voice as MusyX starts one, with no sample (id 0xFFFF) at a stream buffer.

`sl_musyx_shutdown` stops what `hwInit` started. `sl_musyx_get_stats` counts what the kit does not play: voices on a
studio that is not heard, studio inputs, the interaural delay, the voices the DSP's cycle budget dropped, aux callbacks
skipped, and the voice changes and ARAM transfers it refused.

MusyX passes addresses in its `uaddr`, which must be an integer a host pointer fits in: the port declares it as
`uintptr_t`, as it declares the host64 pass's address type ([The host64 pass](porting.md#the-host64-pass)).
`hwSaveSample` takes a sample's bytes in it and gives the sample's ARAM address back. The ARAM addresses the layer and
the rest of MusyX pass each other after that are the console's `u32`: `SAMPLE_INFO`'s `addr`, `hwGetStreamPlayBuffer`'s
result and `hwSetVirtualSampleLoopBuffer`'s `addr`.
`sonar/kit/musyx/layout_check.h` checks the rest of the port's MusyX declarations as the Dolphin SDK kit's does
([Checking the layouts](#checking-the-layouts)): one unit of the port includes it after the port's MusyX headers, with
`SL_MUSYX_CHECK_NO_INTERFACE`, `SL_MUSYX_CHECK_NO_LAYER` or `SL_MUSYX_CHECK_NO_SYNTH` defined for a group of records
those headers lack. The SYNTH group is `SynthInfo`, `SynthSampleHeader` and `SynthSDirData`.

#### A group's data on the host

A game hands `sndPushGroup` a group in the console's form, as it loaded it from the disc: a project, the group's ID,
the samples, a sample directory and a pool, in big-endian order. On the host the rest of MusyX reads them in the
host's order, and reads the directory's entries at `SynthSDirData`'s host size, 0x28 bytes with 64-bit pointers.
`sl_musyx_group_to_host` makes the copies it reads, in the formats MusyX 2.0's runtime reads, and the port's seam
gives them to `sndPushGroup` in place of the console's:

```c
sl_musyx_group* group = NULL;
if (sl_musyx_group_to_host(proj, proj_size, gid, samp, sdir, sdir_size, pool, pool_size, &group) == SL_OK) {
    sndPushGroup(group->project, group->id, (void*)group->samples, group->sdir, group->pool);
    /* ... until sndPopGroup(group->id) has returned */
    sl_musyx_group_release(group);
}
```

- **The project** is copied whole. The chain of groups up to the one pushed is put in the host's order, each group's
  nextOff and ID, and so is that group's header, its five ID lists, and its effects table or its song pages and MIDI
  set-ups. The other groups stay as they were, since the runtime reads only the group pushed.
- **The sample directory**'s entries are laid out at `sl_musyx_sdir_entry`'s size, the host's `SynthSDirData`. The
  bytes after them move by the entries' growth, and each extraData moves with them, as `dataGetSample` adds it to the
  directory's start. The ADPCM information it names is put in the host's order: an `SNDADPCMinfo`, or for a sample
  of compression type 1 a `DSPADPCMplusInfo` with a block for each place a voice may start.
- **The pool** is laid out again, its four chains in its header's order, each entry with room for all the runtime
  reads of it: a macro's steps; a curve as the macros that name it read it, an envelope of 8 or 20 bytes or a volume
  table of 128; a keymap's 2044 bytes, since an effect's key reads entries 128 to 255's panning; and a layer's count
  and entries. Where the runtime reads past an entry's data, the copy holds what the console's runtime read there:
  the pool's next bytes, and zeros past its end. Phantasy Star Online's sound banks need this: one of their curves is
  a DLS envelope of 8 bytes. An envelope's reader swaps its 16-bit fields itself and reads its 32-bit times a byte at
  a time, least significant first, so the copy has the 16-bit fields in the host's order and the times as they were,
  and the reader gives the console's values.
- **The samples** are not copied. The layer reads them in the console's order.

The console's buffers are only read, so a buffer a game checks by its CRC-16 still checks, and a buffer converted
twice gives the same copies. Each call makes copies of its own, so each push is a directory of its own to the
runtime, where the console had one for each buffer; a group pushed again while its first copies are pushed takes
the first copies' samples, as `dataInsertSDir` gives a sample to the directory pushed first. A port that pushes a
buffer more than once at a time can keep one copy for each buffer instead.

The call refuses what the runtime would read past the end of or never finish walking (`SL_ERROR_INVALID_ARGUMENT`):
a chain of groups that leaves the project or loops, an ID range ending at 0xFFFF, a list or table over another
field, an extraData inside the entries, a pool entry whose next one is past the pool, and a list naming a chain the
pool's header has at offset 0, where `GetPoolAddr` would walk the header. It refuses what the host cannot read where
the runtime reads it (`SL_ERROR_UNSUPPORTED`): a field off its alignment, a curve the macros read in two ways, and
copies past 4 GiB. Left to the game, as on the console: a macro whose steps run past its data, and a sample ID the
directory lacks, which `dataAddSampleReference` reads through NULL. The conversion has been tested on groups built
to the console's layout and played through the kit after a push modeled on the runtime's.

#### The original layer's bugs

The kit keeps the layer's behavior, its bugs included, where a game could hear or see a difference. It changes a bug
only where the original read or wrote memory it did not own or left a value undefined. Each one is also noted in the
kit's source, at the code. A port that wants one fixed asks for it here, so that every game on the kit gets the same
layer.

| # | Where, in MusyX's names | The original | The kit |
|---|---|---|---|
| 1 | `aramFreeStreamBuffer` | Its sweep of the free list never moves past an entry it keeps, so freeing a buffer after a kept one drops the kept ones from the list, and their ARAM is not handed out again. | Kept |
| 2 | `salBuildCommandList` | A voice whose envelope ends in the loop over the frame's milliseconds gets message 0 there and again after the loop. | Kept |
| 3 | `salBuildCommandList` | A new voice of compression type 1, 2 or 3 sets no loop type and keeps its block's last one. A type 1 voice in a block that last played a stream or a virtual sample loops as a stream does: its loop's decoder context comes from the loop's own header, and its loops are counted. | Kept |
| 4 | `salBuildCommandList` | A voice that does not loop ends one sample, or one ADPCM nibble, past its last. | Kept |
| 5 | `CalcBusDPL2` | The rears' pan mixes an entry of the Pro Logic II table with the next entry of the stereo table. | Kept |
| 6 | `hwGetPos`, `salBuildCommandList` | A sample of an unknown compression type gets a position, and an address and base, that were never set. | 0 |
| 7 | `salInitDspCtrl` | It does not check two of its allocations, the parameter blocks and the patch lists, and leaks what it took when it fails. | It checks them and fails; the leak is kept, since MusyX never frees that memory |
| 8 | `aramStoreData` | It uploads in chunks through a callback that no MusyX call sets, so that path never runs. | Left out |
| 9 | `SortVoices` | It sorts a studio's voices in a list of 64, which more voices on one studio overflow. | A list of 256, more than the layer's voices |
| 10 | `hwInit` | A failure returns -1 with interrupts left disabled. | Kept |
| 11 | `aramAllocateStreamBuffer` | Its room test wraps for a buffer larger than the room below the stream buffers, so it hands that buffer out over the samples. | Kept |
| 12 | `aramAllocateStreamBuffer` | With no free buffer of the exact size, it unlinks the best fit through the free list's last entry, not the one before the fit: a fit that is the last entry stays on the free list with the used list behind it, and any other makes the free list a loop. | Kept |
| 13 | `salCalcVolume`, `hwSetVolume` | A NaN volume indexes the volume table at 0xFFFFFFFF, a pan or surround pan past 0xBF0000 reads past the pan table, and a pan past 0x7FFFFF reads past the interaural delay's table. MusyX's synthesizer makes none of them. | Each reads the table's last entry; a NaN volume gives a NaN level whatever entry it reads |
| 14 | `aramStoreData` | It transfers a sample's length rounded up to 32 bytes, reading up to 31 bytes past the sample. | It copies the sample's bytes and zeros the rest of the block |
| 15 | `aramStoreData` | It never checks the room left, so samples can run into the stream buffers or past the ARAM. | Kept; a transfer past the ARAM is not copied, and is counted and logged |
| 16 | `salBuildCommandList` | When the frame's voices overrun the DSP's cycle budget, it sends message 1 to each voice it drops, a voice it had just ended with message 0 included. | Kept |
| 17 | `salInitDspCtrl`, `hwSetVolume` | It never sets a voice's studio, which `hwSetVolume` reads to choose Pro Logic II's volumes. MusyX's stream code sets a stream's first volume before the voice's first `hwStart`, so it reads the studio table at whatever the heap held, past the table's end on a heap that was not zeroed. | Each voice starts on studio 0 |

What the kit does differently from the console, apart from bugs:

- The frame runs in interrupt context with interrupts disabled throughout. On the console the layer ran it with
  interrupts enabled, so an ARAM transfer's callback raised during it ran during it; here it runs after it.
- The first active master studio is heard. Another studio's voices run, play their envelopes and report to the
  synthesizer, but are silent, and its aux callbacks do not run. Studio inputs are not mixed.
- The interaural delay and MusyX's HRTF path are not played; a voice that asks for the delay keeps its pan's
  narrowing.
- Which of a voice's sends the DSP mixed is read from its block's mixer control as `HandleDepopVoice` reads it, since
  the microcode is not in the decompilation. In a Pro Logic II studio aux A's surround is mixed under the rears' bit,
  which aux B's left and right also set.
- A voice that does not loop ends when the layer's own position, which it keeps on the CPU from the pitch, passes the
  sample's length, at the start of a frame. Core stops the voice where its data ends, as the DSP did, so between the
  two it is silent and still active.
- `hwInit` reports 32000 Hz, as the layer did; the mix runs at the console's 32029 Hz.

### Ninja

The Ninja kit, `sonar::kit_ninja`, serves Sega's Ninja library and Ginja, its GameCube port, for any game that carries
them. It reads their data from the console's bytes and draws their chunk models and Ginja models on core. It makes no GX call and links
no GX front end: what Ninja and Ginja set on GX is read as data. The game keeps its own Ninja and Ginja code above the
draw, and the port's seam files hand the kit what Ginja handed GX.

- **Reading.** A resource is a run of chunks, each a four-character tag and a little-endian size
  (`sl_ninja_find_chunk`, `sl_ninja_chunk_at`). Object trees are read through an `sl_ninja_source`, a callback that
  serves the bytes at a 32-bit console address: `sl_ninja_buffer_memory` serves a loaded body, and a port can serve
  its own memory map. `sl_ninja_read_object` reads one node.
- **Import.** For a port's importer, which lays a resource out again for the host. A chunk's tag is four characters
  in order and its size little-endian; the words of its body are big-endian. `sl_ninja_chunk_list_size` gives the
  bytes of a vertex or polygon chunk list up to and including its end chunk, and `sl_ninja_chunk_list_to_host` puts
  the list's words in the host's order in place, by each chunk's layout, so the kit reads it with
  `SL_NINJA_SOURCE_HOST_ORDER`. Vertex chunks are 32-bit words but for the last word of a record of Ninja flags,
  16-bit colours or intensities (types 0x25 to 0x28 and 0x2C to 0x2F), which is two 16-bit halves: type 0x2C's
  weight and slot. Polygon chunks are 16-bit words. Both refuse a type Ninja does not define (`SL_ERROR_UNSUPPORTED`),
  where the console would read on, and a chunk that runs past the buffer, and leave a list they refuse as it was.
  `sl_ninja_pof0_read` turns a POF0 table, the relocations after a chunk, into the byte offsets of the words it
  relocates, ascending and without repeats, and `sl_ninja_pof0_write` writes them back in the shortest entries,
  padded with zeros to a multiple of 4 bytes. A table's bytes whose top two bits are 0 are skipped, as the loaders
  skip them, so a table padded otherwise reads the same but is not written back the same.
- **Textures.** `sl_ninja_gvr_parse`, `sl_ninja_gvm_parse` and `sl_ninja_gvpl_parse` read GVR textures, GVM
  directories and GVPL palettes. `sl_ninja_gvr_levels` gives a GVR's levels to the GX format module's texture cache,
  and `sl_ninja_sampler` gives the sampler Ginja's binding leaves, `GXInitTexObj`'s defaults.
- **Poses.** `sl_ninja_node_transform` makes a node's matrix from its parent's with the console's paired-single
  arithmetic in its order, and `sl_ninja_pose` poses a whole compiled tree. Neither has been compared with matrices
  taken from the console.
- **The chunk compile.** `sl_ninja_compile_chunk` runs a tree's chunk models as Ninja's draw runs them, its vertex
  cache included, and makes one core model of what they draw; with `SL_NINJA_COMPILE_MODEL` it compiles a single
  model. A vertex one node wrote stays in that node's space, drawn by its joint, so a pose is the nodes' matrices and
  nothing more. The console sums a vertex that weighted writes add up in eye space, each node's matrix times its
  point times its weight, and what the weights leave of 1 stays at the eye; such a vertex is drawn by core's terms
  (`sl_mesh_desc.terms`) as that same sum, in every pose: a term for each node's writes by its joint, at their
  weighted mean in the node's space where their weights share a sign, and a term of what the weights leave of 1 by
  the view joint, whose transform is the view's inverse, so the sum is the console's in world space. A colour list's
  write leaves the eye's up, (0, 1, 0), as its entry's normal, which a term of the view joint gives where the strip
  uses normals. Any number of nodes may write a vertex, and these vertices are counted (`term_vertices`). A
  vertex whose writes read their matrix scrambled, or whose strip names more joints than a section holds, is summed
  on the CPU at each draw, and counted (`sl_ninja_model_get_counts`). `sl_ninja_model_check_skin` compares a pose's
  GPU vertices with the console's sum, for a port's sweep of its models. A compiled model is data until it is
  released, and owns its core meshes and model only when core's render module was running at the compile.
  `sl_ninja_compile_chunk_host` compiles a tree a port's host build keeps in its own memory as host structures, with
  pointers of the host's size (`sl_ninja_host_object`, `sl_ninja_host_chunk_model`), such as a model in a game's own
  data that no load brought: it reads the objects, models and lists once into the console's layout and compiles that
  as the same tree from the console's memory, and gives each node's object and model where the host keeps them.
- **The chunk draw.** An `sl_ninja_draw`, one per thread that records frames, keeps the materials its draws make. The
  port calls `sl_ninja_draw_advance` once a frame, and `sl_ninja_draw_chunk` for each model Ginja draws. It passes
  the nodes' eye-space matrices, the core view's view matrix, the texture list the game bound, the lights and ambient
  colour, the draw's render flags, and the state Ginja's draws left (`sl_ninja_draw_state`). The draw records one
  instance. Its joints are the nodes' matrices, and each section's lighting, combiner, blend, depth writes and alpha
  test follow the strips' flags and the chunks before them as Ginja's draw sets them. The result gives the state the
  draw leaves, for the next draw's start, and counts the sections the pass left out and those drawn otherwise than
  the console would.
- **The nodes a walk draws, and what the draws are.** A chunk or Ginja desc may name the nodes the game's walk drew
  this time, a bit a node (`drawn_nodes`), for a model compiled with `SL_NINJA_COMPILE_ALL_NODES` whose game hides
  nodes frame by frame: the sections of the others draw nothing (`hidden_sections` in the result), and their strips
  or records set none of the state the draw follows from one to the next, as the console runs no list of a node it
  does not draw. A node left out still takes its matrix. A desc may also give the instance a class (`cls`, as
  `sl_instance_desc.cls`) and flags added to each of its draws (`draw_flags`), for the port that knows what a draw
  is. The three fields and `hidden_sections` were appended: a desc or result of the size before them is read and
  written as before.
- **The game's writes into a model.** A game that scrolls a texture by adding a step to a model's stored coordinates
  each frame, or that changes a Ginja record's texture or wraps in the model's own parameters, does not make the
  model's bytes anything a draw reads: the port's seam keeps what the write would have left as a value and gives it
  to the draw. A desc's `uv_offsets` (`sl_ninja_uv_offset`: a node whose model was written, the texture index a
  chunk write names, and the steps' sum in the stored coordinates' units) move the sections the console's write
  reaches by a texture transform, which core blends between ticks the short way across a wrap: for a chunk draw the
  type 0x41 and 0x42 strips right after a texture chunk of that index in the model's list, with
  `SL_NINJA_UV_UNCLAMP` their clamps cleared as `scroll_chunk_plist_uvs` clears them; for a Ginja draw the sections
  whose coordinates 0 are 16-bit pairs read by index from an array the model lists as coordinates 0 or 1. A Ginja
  desc's `texture_writes` (`sl_ninja_texture_write`: a node, a record by its list and index, and the texture index
  or the repeat wraps written) change the texture or the sampler of every section whose texture that record's
  parameter bound. One entry stands for one model's writes: every node that draws the same model follows, as on the
  console, where they share its bytes. A compile marks what a write can reach (a chunk strip's texture chunk and its
  node; a Ginja section's array and the record that bound each of its maps), so a draw looks nothing up in the
  source. The fields were appended: a desc of the size before them draws as before, and so does one that gives none.
  Not drawn as the console draws it: a chunk write that lands on another chunk than a strip of those two types (the
  console corrupts its words), and a Ginja write of fewer entries than the array has (the draw moves the whole
  array).
- **A looping motion's wrap.** A desc's `motion_frame` and `motion_frames` are the frame a motion draw poses the
  tree at and the motion's length in frames (its `nbFrame`), which the seam knows from the game's call. The draw
  gives each joint, the view joint excepted, that phase (`sl_xform_set_phase`), so core never blends a wrap's two end
  poses backward through the loop: a joint whose step restarts at the wrap holds the pose the motion restarts to
  between those two ticks, and a loop whose last key leads into its first blends on
  ([Looping motions](time-and-frames.md#looping-motions)). A draw that poses by two motions at once gives none. Zero
  frames, and a desc of the size before the fields, give none; a frame that is not finite, or a negative length, is
  refused. The fields were appended to `sl_ninja_chunk_desc` and `sl_ninja_ginja_desc`.
- **GX's swap on a model.** A chunk or Ginja desc's `swapped`, `ras_swap` and `texture_swap` are GX's swap tables for
  stage 0 as the game's state picked them when the draw's nodes were drawn, the rasterized color's and the sample's
  channel selects, as `sl_ninja_screen_state` gives them for the screen's draws: a game that reads alpha in every
  channel of a model (a swap of 3, 3, 3, 3) draws it so. The draw's first stage reads through them as a combiner's
  swap tables 1 and 2; the later stages read as before (only stage 0's swap is given). A swapped draw is a material
  of its own. A desc of the size before the fields, an unswapped one and one whose tables read each channel as itself
  draw as before; an entry past 3 is refused. The fields were appended to both descs.
- **The Ginja compile.** `sl_ninja_compile_ginja` reads a tree's Ginja models, or one with `SL_NINJA_COMPILE_MODEL`:
  each a list of vertex arrays and two lists of draw records, a record being a display list and the parameters Ginja
  applies before it. It follows each draw the console runs (both lists, the secondary alone, the shadow pass) once,
  the parameters kept from one model to the next as Ginja's cache keeps them, and decodes each display list once
  with the GX format module's decoder under the vertex state they set. Display lists and vertex arrays are read
  big-endian, as GX reads them. Its counts say which records read state no record set before them, which parameters
  the console's handlers would misread, and which draw commands it left out.
- **The Ginja draw.** `sl_ninja_draw_ginja` records a compiled Ginja model as one core instance. Each record's lighting
  channels, TEV stages (PASSCLR or MODULATE, and the game's post stages below), texture generators and their matrices,
  textures, blend, depth and alpha test come from its parameters, the records before it, the desc's start state, list
  mask and render flags, as `apply_ginja_material_params` and `draw_ginja_model_lists` set them. Logic ops core has no
  write for are drawn with a blend close to them, as Dolphin draws them, and counted (`logic_blends`). The result gives
  the cache and GX state the draw leaves. A motion walk's draw loads its normals and its environment matrix as
  `draw_ginja_motion` does and ends with `end_ginja_model_draw`'s reset; with `SL_NINJA_GINJA_QUEUED` it is drawn as
  Ginja's model queue draws a tree (`draw_ginja_model_with_motion`): each node's own matrix for both, and no reset.
- **The game's post stages.** A game that sets Ginja's post counts (`set_ginja_channel_counts` under the render flag
  0x80000) draws more stages and generators after each record's own, set by the game on GX before the draw, as a
  projected shadow's decal is. With `SL_NINJA_DRAW_EXTRA_STAGES` the desc's `extra_stage_count` and
  `extra_texgen_count` are added to every record's counts, and `stages` and `texgens` give the game's: a stage's
  coordinates, texture map, channel and `GXSetTevOp` mode (`sl_ninja_tev_mode`: MODULATE, DECAL, BLEND, REPLACE or
  PASSCLR) and its texture, which may be a copy target, and a generator's function, source and matrix as
  `GXSetTexCoordGen` takes them. A stage or generator the record sets is the record's; one neither sets is GXInit's.
  The result counts the sections drawn so (`extra_drawn`).
- **The game's indirect stages.** GX's indirect state is not a record's: the game sets it before a draw, as a river's
  or a seabed's warp is, and every record drawn while it stands reads it. The desc's `indirects`, `stage_indirects`,
  `indirect_matrices` and `indirect_scale_exp` give it as `sl_ninja_screen_tev` does, and a record's stage, its own
  or one the extra counts add, offsets its coordinates by the lookup its use names, through core's combiner. The
  coordinates are scaled as GX scales them, by the size of the map the last stage reading them reads, else the last
  indirect stage's: a texture parameter's by its texture, a given map's by `map_sizes`. An indirect stage's map holds
  what a record's stage reads there, else the given stage's or indirect stage's texture of it; one with no texture
  leaves the record undrawn (`missing_textures`). A desc with no indirect stage draws as before. Every material the
  kit makes, a chunk draw's or a Ginja draw's, states its indirect stages, none where none are given
  (`SL_MATERIAL_INDIRECT_STATED`): core tells the kit's water from those stages alone, not from a texture the game
  scrolls ([Draw classes](rendering.md#draw-classes-and-rule-files)).
- **Every node.** Both compiles leave out a hidden node's lists (`SL_NINJA_EVAL_HIDE`), as the console's walks do.
  With `SL_NINJA_COMPILE_ALL_NODES` they compile every node's, in the walk's order as if none were hidden, so that a
  draw can leave out the nodes a game hides frame by frame. A static walk still leaves out a broken-off node's
  children. Its key is not the default compile's. Where a hidden node's vertex list writes cache entries another
  node's strips read, the console's draw without that node reads what the entries held before it, which the model
  does not keep: the chunk compile counts those strips (`hidden_reads`). Without the flag a compile makes the same
  model as before the flag.
- **Morphs.** A game that writes a weighted sum of several models' vertex records into one model's, as a character's
  proportions blended from a thin, a tall and a wide shape, draws it by `sl_ninja_morph_create`: the base model and
  keys, chunk compiles of trees of the same nodes, each key a morph target. Their nodes pair in the walk's order, node
  i with node i, as such a blend pairs tables of the trees' nodes, and a node past the other tree's last pairs with
  none. For each of the base's writes that the key's node writes alike (the same number of writes, each of the same
  record type, slot, weighting and layout), the key's position and normal less the base's is its move; `moved_nodes`
  limits the moves to the nodes the game writes.
  Each part of a vertex of the base's core meshes, as the compile makes it, moves by its writes' moves: a node's writes
  summed as one part by their weighted mean move, a part of one write by that write's move, and a part of the view joint
  not at all, so a vertex of several nodes moves as the console's sum of the moved writes does. The base's core meshes
  are made again with a target per key, built once: a rigid vertex's delta in the rigid mesh, and each term's in the
  terms mesh, which core morphs before it sums them; a mesh no key moves takes no targets. A chunk desc's `morph` and
  `morph_weights` then draw the base at those weights on the GPU, through core's morph targets
  ([Rendering](rendering.md#morph-targets)), with no pass over the vertices on the CPU and no read of the game's bytes;
  a CPU section sums its moved writes each draw. Weights that add up to 1 draw the weighted sum of the keys' writes.
  With `SL_NINJA_MORPH_NORMALIZE` a normal a key of nonzero weight turns is made unit length again. The morph's counts
  (`sl_ninja_morph_get_counts`) say what draws otherwise than a key's own compile would: key nodes that do not write
  alike (`unmatched_nodes`), whose writes do not move; vertices with a part its moves cannot follow, a node's writes
  whose weights add up to 0, which the compile leaves out, or several writes in one part whose normals a key turns under
  `SL_NINJA_MORPH_NORMALIZE`, made unit length as their sum rather than each (`spread_vertices`); and weighted writes
  whose weight a key changes, drawn at the base's (`weight_changes`).
- **Shape motions.** Ninja's shape draw (`njDrawShapeMotion`'s chunk walk) writes each draw, into each node's vertex
  list, every record's position, and normal, blended from the two keys of the node's row around the frame: a pass over
  the vertices on the CPU, and a vertex list the draw reads anew. `sl_ninja_shape_create` makes the shape motion a
  morph once: the base, a chunk compile for the motion walks, and the motion's rows, row r the r-th node in the walk's
  order without `SL_NINJA_EVAL_SHAPE_SKIP`, as the shape draw takes them. Each key is a target that moves its row's
  node's writes from the base's records to the key's: the compile keeps a node's writes in its list's order, one a
  record, so write i is the key's floats 3i to 3i + 2, and its normal the normal channel's record among those with
  normals. Channels with the same frames share targets, one per key. `sl_ninja_shape_weights` gives a frame's weights
  as Ninja's key search finds them, by its halving search: the last key at or before the frame's whole part at 1 less
  the rate, and the next at the rate, past the last key the first, at the frames past the last, as Ninja extrapolates.
  They add up to 1, so the base's records weigh nothing, and a chunk desc draws the morph (`sl_ninja_shape_morph`) at
  them through core's morph targets. A base with vertex chunks the compile skips is refused, as the keys count their
  records too, and so are rows of more keys than core's morph targets (`SL_MESH_MAX_MORPH_TARGETS`).
- **The textures a model reads.** `sl_ninja_model_textures` gives the indices into the texture list that a compiled
  model's strips, or its Ginja records' texture parameters, bind, each once. A draw reads the list's entries at those
  indices, and at its start state's texture where a strip or record binds none, and no others, so a port can fill
  just those entries of a long list each draw.
- **The store.** `sl_ninja_model_write` writes a compiled model, chunk or Ginja, as bytes an importer keeps, and
  `sl_ninja_model_read` makes the model again from them at load, without the console's bytes. The bytes are the same
  on every host, 32-bit or 64-bit, and in every write: every field little-endian at a fixed place, floats by their
  bits, no pointers, no padding from memory. They begin with the magic `SLNM`, `sl_ninja_compile_version`, their
  size, the kind, the compile's flags and the key, then the counts, the nodes, and the compile's data (the chunk
  compile's terms, values, strips, sections, vertices, indices and joint maps; Ginja's snapshots, visits, sections
  and the layouts' vertices and indices). Core's mesh and model, the mesh's offsets and Ginja's node ids are made
  again by the read, not written. The read checks the bytes whole before it makes anything and never reads past
  their size: their size must be their header's, and every count, index, range and value one a compile makes, or it
  returns `SL_ERROR_IO`; bytes of another version return `SL_ERROR_VERSION_MISMATCH`, and the importer compiles
  again. Read while core's render module runs, the model owns its core mesh and model as a compile's does; read
  with the module stopped, it is data, which the draws refuse. The nodes' addresses are written as the compile read
  them, so a model compiled from relocated bytes names the console's addresses it was compiled at; binding them to a
  load is the port's, by the bindings.
- **The bindings.** An `sl_ninja_bindings` table holds the compiled models a port has bound to the addresses a game
  loaded their bytes at, so that a draw finds its model by the address it is handed and never reads the bytes.
  `sl_ninja_bindings_bind` binds a root, the tree's `NJS_OBJECT` or the one model a `SL_NINJA_COMPILE_MODEL`
  compile made, under the walk it was compiled for (static, motion or model alone), to the compiled model, with each
  node's model address and its index in the model; `sl_ninja_bindings_find` finds a binding by root and walk,
  `sl_ninja_bindings_find_inner` a tree's binding by one of its other nodes, where a game's draw of a part of a
  model begins its walk (`njDrawObject` of a node's child), when the bind gave the tree's nodes,
  `sl_ninja_binding_find_node` a binding's nodes by a model's address, and `sl_ninja_bindings_model_count` the nodes
  of every binding at one, which is 0 for a model a game draws that nothing bound. `sl_ninja_bindings_unbind`
  unbinds every root in a range of memory, as when the game frees it or loads other bytes into it, and calls the port
  back for each, which releases the model when nothing else binds it: the table does not own models. The table keeps
  its roots in their addresses' order, so a find and an unbind of a range are a search, never a walk of the table.
  It is not thread-safe: a port calls it from one thread at a time, as a Dolphin SDK game's threads, which run one at
  a time under the `dolphin_os` kit's lock. The format the importer keeps the models and their places in is the
  port's.
- **The screen draws** (`sonar/kit/ninja/screen.h`). An `sl_ninja_screen` records the 2D a game draws straight to GX
  around Ninja, its sprites, fades, windows, text and lines, as core's views and frame meshes. The port's seam, which
  substitutes the game's screen draws, keeps the game's arithmetic and passes `sl_ninja_screen_draw` what GX was
  handed: the vertices, the primitive (quads, triangles, strips, fans, lines or line strips) and an
  `sl_ninja_screen_state` it keeps from the game's own state calls: the position matrix, GX's projection, viewport,
  scissor and scissor box offset, the texture and its sampler, the blend mode with its logic op, the depth mode and
  early depth, the alpha test, the cull and GX's swap tables for the stage. Each vertex is transformed on the CPU, and
  drawn through the game's own projection with row 3 added to row 2, so 2D keeps its depth against 3D. The material is
  one stage, the texture times the vertex color or the vertex color alone, with the blend, depth and alpha test mapped
  as the Ginja draw maps them, one mapping for both. A swapped state (`swapped`) reads the rasterized color through
  `ras_swap` and the sample through `texture_swap`, each GX's four channel selects, as a combiner's swap tables; a
  swapped material is a material of its own. Draws batch: a draw of the open run's view, material, texture, sampler and kind joins
  it, and a run of the last recorded view records into it. A quad that covers the frame is a fill anchored
  `SL_ANCHOR_STRETCH`, by the JSystem kit's rule; every other view is `SL_VIEW_2D`, so it scales with the UI, centered
  unless the seam marks it. The state's marks say what the console's 4:3 frame cannot: an `anchor` puts the game's 2D
  against an edge or a corner of a wider display, or with `SL_ANCHOR_STRETCH` stretches it across, as a cutscene's
  bars; the kind `SL_NINJA_SCREEN_OVER_SCENE` draws in a stretched view whose projection widens as the scene's does,
  for what the game places by the scene's projection, as a lens flare, and marked `SL_VIEW_OVER_SCENE`, so it is drawn
  over the finished scene, after its bloom and occlusion ([Rendering](rendering.md#bloom-and-ambient-occlusion)); the
  kind `SL_NINJA_SCREEN_EDGES` draws the
  game's 2D as the automatic kind does, its view `SL_VIEW_EDGES` as well, for a menu's rules and bars that reach the
  frame's edges and so reach the display's ([Rendering](rendering.md#a-views-edges)), though with `SL_ANCHOR_STRETCH`
  it is stretched without the flag, and a fill is a fill whatever the kind; and `text` marks a font's glyphs with
  `SL_DRAW_TEXT`. A kind past `SL_NINJA_SCREEN_EDGES` is refused. Each view's id is its kind's, its flags among them,
  so it pairs with the last frame's of its kind. Each run's frame mesh has an id made from what it draws, its view's
  id, its material, its texture, its kind, its vertex count and texture coordinates, and its order among the frame's
  runs alike, and is marked `SL_DRAW_SMOOTH_2D`: with `sonar.video.smooth_motion` on, it pairs with the last frame's
  run that drew the same and blends its positions, colors and texture coordinates, so menus slide and fade between
  the ticks; a run whose drawing changed pairs by its place, so a window that opens, its corners cropped anew each
  tick, opens smoothly and text that types out keeps its glyphs, and a glyph turned another pairs with none
  ([2D](time-and-frames.md#2d)). The runs of draws the seam marks `unordered`, a list the game rebuilds each tick in an
  order of its own, as its particles' sprites, are not marked and pair with none. A draw over the scene the game
  placed in the scene's eye space, a particle's sprite it projected from the world through the tick's camera, takes
  that camera in `scene_view`: the kit records its vertices in that view's world, the matrix's inverse times the
  position matrix times each, under that camera, so at a present between two ticks core shows it through the scene's
  blended camera as it shows the world ([Interpolation](time-and-frames.md#what-blends)), and a sprite that pairs
  with none stays where the world shows it, not a part of a tick ahead. A matrix that cannot be inverted is refused.
  The port calls `sl_ninja_screen_flush` before it records by other means and `sl_ninja_screen_end_frame` once a
  frame. Draws that draw nothing are counted and recorded as nothing (`sl_ninja_screen_get_stats`).
- **The game's 3D drawn through GX** (`sl_ninja_screen_draw_world`, the same header). The 3D a game writes with
  `GXBegin` each frame, its trails, particle strips, lines and fans in the camera's space, draws in the same
  material as the screen's 2D, into the scene view the port recorded, as one frame mesh a draw under an id the port
  gives (`sl_ninja_screen_world`), so the presenter blends it with the last frame's mesh of that id. Its vertices are
  recorded in the view's world, the view matrix's inverse times the position matrix times each, as handed where the
  two are one. A line of a width, `GXSetLineWidth`'s sixths of a pixel, is drawn as quads that wide
  ([Rendering](rendering.md#meshes)): each segment, through the projection and the viewport, widened across its longer
  axis on the screen, half the width on each side, and cut at the near plane, so the mesh's count stays the draw's.
  The draw closes the screen's open run first, so the frame keeps the order of the 2D and the 3D. A draw the game
  sets more TEV for than the state's one stage takes it in `sl_ninja_screen_world.tev` (`sl_ninja_screen_tev`): the
  further stages and texture generators as the Ginja draw takes the stages a game adds, the indirect stages
  (`sl_ninja_indirect_stage`), each stage's use of one (`sl_ninja_tev_indirect`, `GXSetTevIndirect`'s arguments), the
  indirect matrices with their scale exponents, the texture matrices the generators name and each map's size, all as
  GX numbers them, which core's combiner takes as they are. A generator's matrix is a transform of the frame under an
  id made of the draw's, so it blends with the last frame's; one of `GX_TG_POS` reads the position before the state's
  position matrix, taken to the view's world. So a refraction draws as on the console: a projected matrix samples a
  copy of the frame (`sl_frame_copy`), its coordinates offset by an indirect lookup. A stage or indirect stage whose
  map has no texture draws nothing (`empty`); a tev GX would misread is refused.

What the kit draws otherwise than the console, and counts:

- A textured strip that asks for the game's own extra TEV stages (`SL_NINJA_DRAW_EXTRA_STAGES`) is drawn without
  them (`extra_stages`), and so is a Ginja record whose desc gives no extra counts, or whose own counts and the extra
  ones pass 16 stages or 8 generators.
- A stage's use of an indirect stage that takes its level of detail from the offset coordinates
  (`sl_ninja_tev_indirect.utc_lod` 0) takes it from those before the offset, as core draws every stage.
- A section whose strips' masked flags ask for another path than the compile took, the environment flag among them,
  is drawn with the compile's path (`path_changes`).
- A section whose texture is not in the list, or has a zero handle, is not drawn (`missing_textures`).
- A Ginja record whose vertex or material state no record before it set: the vertex state draws nothing
  (`unset_vertex_state`), and the material state is GXInit's (`unset_material_state`), where the console reads what
  an earlier draw left.

The compiles and draws have been tested on models built to the console's layout, and so has the store: every model
the kit's tests compile, under both walks and with every node, is written and read back, and where the test runs
the render module, drawn again, its frame compared with the compile's on the null sink. The compiles have also compiled one
game's: Phantasy Star Online's port compiles the models of 135 of its disc's files, the chunk trees of 34 and the Ginja
models of 101, relocated as the game relocates them, and each compiles; its test prints what each compile leaves out,
and seven of its NPC trees leave 1,298 vertices to the CPU. The draws have not run on a game's models, and nothing has
been compared with the console's frames. The screen draws have been tested on the null sink and have drawn one game's
frames: Phantasy Star Online's port draws its boot to the title through them, on lavapipe in its tests, with the
pictures checked by eye, not against the console's. The import's POF0 read has run on those 101 scene files; its chunk
lists in the host's order have not run on a game's. A census of the 198 loose Ninja files on Phantasy Star Online's
disc, made outside the tests, found only chunk types Ninja defines, records that fill their chunks, the weight and slot
in type 0x2C's halves, and every POF0 table in the form `sl_ninja_pof0_write` writes, byte for byte; Ninja models inside
the disc's archives were not read.

### AVE-TCP

The AVE-TCP kit, `sonar::kit_avetcp`, is AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter,
on core's network ([Networking](networking.md)): the 55 functions a game calls, its TCP and UDP sockets, its name
lookups and its set-up, under AVE-TCP's names with C linkage. The host's sockets carry the game's connections: no
packet is built, no adapter driven and no stack run. The game's own network code, its protocol and its sessions, is
the game's, compiled as its decompilation has it. A port leaves the stack's units out of its build and links the kit.
As with the Dolphin SDK kit, AVE-TCP's names are declared by the port's decompilation and not by sonarlib, and the kit
is a static library in every build, the shared one too, whose functions carry no `SL_API`. Where a name the stack had
is lost, the kit takes pso-decomp's. `sonar/kit/avetcp/avetcp.h` lists the names and what each does on core.

A port sets the kit up before the game's `avetcp_init`, and tells the SDK kit that the broadband adapter is there,
since the game asks EXI for it before it starts the stack:

```c
sl_avetcp_desc desc = {SL_SIZE(sl_avetcp_desc)}; /* desc.net: how to start core's network, if the port has not */
const uint32_t adapter = 0x04020200u;            /* EXI's type of the broadband adapter */
const uint32_t none = 0xFFFFFFFFu;               /* and of no adapter */
sl_result result = sl_avetcp_init(&desc);
sl_dolphin_sdk_set_exi_type(0, 2, result == SL_OK ? &adapter : &none);
```

`sl_avetcp_init` returns `SL_ERROR_UNSUPPORTED` on a host without sockets and in deterministic mode, and the game
then goes on as on a console without an adapter. `sl_avetcp_shutdown` ends what the game's `avetcp_init` made, if
`avetcp_term` did not, and stops core's network if the kit started it. `sl_avetcp_get_stats` counts what the kit did
otherwise than the console: datagrams a receive function declined, datagrams cut short or from another remote, calls
of what it leaves out, and host failures it gave the console's codes for.

The kit runs the stack's thread as a game thread in core os, at `NetSetDefaultThreadPriority`'s priority, and the
game's completions and receive functions run on it, as they ran on the console's dispatch thread. Net's call backs
only queue the work for it. A call with no completion function waits for its result, and the stack's thread runs
meanwhile.

`sonar/kit/avetcp/layouts.h` has the records the game and the kit share, with the host's pointers, as pso-decomp
declares them. `sonar/kit/avetcp/layout_check.h` checks a port's declarations against them as the Dolphin SDK kit's
does ([Checking the layouts](#checking-the-layouts)), in groups by header: `SL_AVETCP_CHECK_NO_UDP`, `_RECEIVE`,
`_IPV6`, `_TCP`, `_TRANSPORT`, `_INTERFACE` and `_PPP` skip a group the port's headers lack, and another
decompilation's port checks its own names with `SL_AVETCP_SAME_SIZE` and `SL_AVETCP_SAME_FIELD`. AVE-TCP's `uaddr`
must be an integer a host pointer fits in, so the port declares it as `uintptr_t` and `saddr` as `intptr_t`.

Addresses are in the console's memory order, which is network order: a `NetworkAddress` holds the address's bytes, and
a 32-bit address the game passes or the kit writes as a number holds them as the console's memory held them, which on
a little-endian host is not the number the console saw. Ports and lengths are numbers.

#### Differences, said and not hidden

- **The host's TCP runs the connection**: its windows, retransmits and timeouts. The free room `tcp_stat` gives is
  the kit's ring, not the peer's window. A send completes when the kit has its bytes, as the console's completed when
  its ring had them, not when the peer acknowledged them. `tcp_connect` turns off the host's send delay, since the
  console's stack gave each send to the wire at once.
- **Timing is the host's.** Completions run on the stack's thread when the host's sockets are ready, not on the
  console's timers, and the host's sockets wake it through a queue rather than an interrupt.
- **Set-up.** DHCP gives the host's own IPv4 address, with an all-ones mask, since the host's network is already set
  up, and returns 1, the console's "no answer", when the host has none. The gateway and DNS servers are 0, and the
  lease never ends. ARP, the interface, the loopback and the routes check their arguments and do nothing. The work
  area a game gives is not used. The transport's parameters default to the console's when the game reads them before
  it sets them.
- **Names go to the host's resolver**, through `sonar.net.hosts` first, not to the servers DHCP or the game gave,
  which are kept for the console's checks. A host that has as many lookups as it keeps is -0x43, and a host that
  cannot be asked -0x45.
- **TCP.**
  - `tcp_bind` checks the address and port against the TCBs that are bound, not against every TCB.
  - A send on a TCB still connecting returns -4.
  - `tcp_delete` frees its TCB at once, after one try at sending what its ring holds.
  - A listening TCP socket is left out.
- **UDP.** The event function is told 0xFF when a socket closes and 0x80 when the host cannot reach a destination.
- **Left out**, each call counted: PPP, PPPoE and the modem (`ppp_init` returns -1, the console's failure, so a game's
  PPPoE path stops at once), and `dns_get_addr`'s call back mode, which returns -2. IPv6 interface set-up and the
  stack's ICMP events are left out too.
- **Bugs not kept.** The console's `dns_close` read one entry past its table; the kit checks the index.
- **Threads.** `avetcp_term` on the stack's own thread, from a completion, returns -1, since the thread cannot end
  itself. A call that waits, made from a completion on the stack's thread, would wait forever, as no other thread
  makes its completion; a game's call backs make none.

The kit is tested on the host's loopback with the game's call patterns, not yet against a game's server.

## Formats

The format modules read the console's data. They rest on base, and the GX format on core too, never on a kit, so a
port's importer and tools use them as kits and seam files do.

| Format | Target | Headers | What it reads |
|---|---|---|---|
| GX | `sonar::fmt_gx` | `sonar/fmt/gx/texture.h`, `display_list.h`, `mesh.h`, `material.h`, `copy.h`, `texture_cache.h`, `projection.h` | GX's textures, display lists, register state, materials, copies and projections |
| Disc | `sonar::fmt_disc` | `sonar/fmt/disc/disc.h` | GameCube disc images |
| Card | `sonar::fmt_card` | `sonar/fmt/card/card.h` | Memory card images and their files |
| PRS | `sonar::fmt_prs` | `sonar/fmt/prs/prs.h` | Sega's LZ compression |
| AFS | `sonar::fmt_afs` | `sonar/fmt/afs/afs.h` | CRI's archives, members read by index |

- **GX** decodes textures in every GX encoding, decodes display lists into vertices and register writes, welds decoded
  draws into indexed meshes, tracks the BP and XF registers a list writes, and turns that state into a classic material
  and its per-draw values or into a copy. Its texture cache makes the renderer's textures from GX texture data once per
  content hash, at a texture's first draw or, made ahead, when the game loads it. A port's importer uses it on the
  game's files, and kits and seam files on what the game builds as it runs
  ([GX data in kits](rendering.md#gx-data-in-kits)).
- **Disc** reads a GameCube image (GCM, often named `.iso`): its header, system files and file system, through a read
  callback, so the image can be a host file, a file in the virtual file system or memory. It recognizes Wii images and
  compressed or container formats, such as RVZ, but cannot read them. `sl-disc` is built on it.
- **Card** reads and writes whole card images, their directory and block table, and the GCI, GCS and SAV files that
  carry one card file, so saves move between the save store, Dolphin and the console's save tools. The card kit is
  built on it, and `sl-card` on the card kit.
- **PRS** decodes and encodes the LZ77 compression Sega's games keep most of their files in, Phantasy Star Online's
  among them, as the console's decoder reads it. A decode allocates nothing, checks every copy against the output's
  start and stops at the stream's end marker, so `sl_prs_decoded_size` also gives a stream's own size when padding
  follows it. The encoder's streams are the console's format, not Sega's encoder's bytes: an importer that checks a
  converted file checks its decoded bytes.
- **AFS** reads and writes the archives in which the games built on CRI's ADX keep files they read by index, Phantasy
  Star Online's classes' textures and models among them: the table of members, each member's place and, when the
  archive has one, its name table's records. CRI's file reader, ADXF, finds a member by counting sectors from the
  first, so it reads an archive right only when the members are packed; `sl_afs_read` says whether they are, and
  `sl_afs_write` always packs them, with every unused byte zero. A name table's offset and size follow the members'
  or, as some tools wrote them, Phantasy Star Online's sound.bin's among them, lie just before the first member;
  `sl_afs_read` says which (`sl_afs_names`). An importer that converts each member of an archive writes it again
  with the first member's offset and the name table it read, in the same place, and an archive the disc's tools
  wrote comes back as the same bytes. Nothing allocates.

[File formats](file-formats.md) describes the files sonarlib itself writes.
