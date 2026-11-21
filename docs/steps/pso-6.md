# Step 6: The Dolphin SDK's glue

After this step, sonarlib defines the Dolphin SDK's functions that Phantasy Star Online calls, under the SDK's own
names and over sonarlib's kits and core, so the game's code calls `OSCreateThread`, `DVDOpen`, `CARDMountAsync`,
`ARQPostRequest` or `PSMTXConcat` as the decompilation has it and reaches the host. The glue is one module,
`kits/dolphin_sdk`, for any GameCube port: a port links it and defines none of these functions itself (decisions.md
D53). The game's SDK units stay left out of the port, as they are now.

It has three parts:

- upstream, in pso-decomp, the SDK's functions that the decompilation names `Dolphin_` given their SDK names back, and
  the game's functions that held those names given their own;
- in sonarlib, `kits/dolphin_sdk`: the glue, a header for its set-up, a header a port's layout check includes, and
  `sl_port.py sdk`, which lists the SDK functions a port's game calls that the glue does not define;
- in Project OSP, the glue linked into `osp_game`, and tests that check the SDK's layouts against the decompilation's
  headers and call every SDK function the game calls.

Animal Crossing's port keeps its own glue until M7's step 1d moves it onto this module and adds what it calls that
Phantasy Star Online does not.

## What the game calls

The census of 2026-11-20, at `osp` 1e62a2507: from the game's units and MusyX's, by the decompilation's split and
symbol files, 262 of the SDK's 535 functions with a global name are called. Step 6 defines 182 of them; GX's 80 are
left to steps 10 and 11 ([What it leaves out](#what-it-leaves-out)). `sl_port.py sdk` counts the same 182 at the
pin the step ends on, 59ec9b76c, and finds every one defined.

| Library | Functions | Uses | Called from |
|---|---|---|---|
| OS | 61 | 385 | the game, and MusyX for interrupts, caches and the tick |
| CARD | 29 | 152 | the game's saves |
| matrices (`mtx`) | 21 | 91 | the game |
| VI | 12 | 74 | the game |
| SI | 12 | 28 | the keyboard's and the pads' code |
| DVD | 12 | 54 | the game and CRI's file system |
| EXI | 10 | 286 | the modem's and the broadband adapter's drivers |
| AR and ARQ | 7 | 29 | CRI's ADX and MusyX |
| PAD | 6 | 16 | the game |
| AI | 4 | 6 | MusyX |
| DSP | 4 | 8 | MusyX |
| GBA | 3 | 6 | the game's GBA link |
| PPC | 1 | 27 | `PPCSync` |

The functions, by library:

- **OS:** `OSInit`; interrupts (`OSDisableInterrupts`, `OSEnableInterrupts`, `OSRestoreInterrupts`); the time base
  (`OSGetTime`, `OSGetTick`, `OSTicksToCalendarTime`); the arena (`OSGetArenaLo`, `OSGetArenaHi`, `OSSetArenaLo`) and
  heaps (`OSInitAlloc`, `OSCreateHeap`, `OSSetCurrentHeap`, `OSAllocFromHeap`, `OSFreeToHeap`); threads
  (`OSCreateThread`, `OSResumeThread`, `OSSuspendThread`, `OSCancelThread`, `OSSleepThread`, `OSWakeupThread`,
  `OSYieldThread`, `OSGetCurrentThread`, `OSIsThreadSuspended`, `OSIsThreadTerminated`, `OSSetThreadPriority`,
  `OSGetThreadPriority`, `OSInitThreadQueue`, `OSDisableScheduler`, `OSEnableScheduler`, `__OSReschedule`); message
  queues (`OSInitMessageQueue`, `OSSendMessage`, `OSReceiveMessage`); mutexes (`OSInitMutex`, `OSLockMutex`,
  `OSUnlockMutex`); alarms (`OSCreateAlarm`, `OSSetAlarm`, `OSCancelAlarm`); contexts (`OSClearContext`,
  `OSSetCurrentContext`, `OSGetCurrentContext`); caches (`DCFlushRange`, `DCFlushRangeNoSync`, `DCInvalidateRange`,
  `DCStoreRange`, `DCStoreRangeNoSync`, `ICInvalidateRange`, `LCEnable`); the console's settings (`OSGetSoundMode`,
  `OSSetSoundMode`, `OSGetProgressiveMode`, `OSSetProgressiveMode`); reset (`OSResetSystem`,
  `OSRegisterResetFunction`, `OSGetResetButtonState`); modules (`OSLink`, `OSUnlink`); and `OSReport`, `OSPanic`.
- **CARD:** `CARDInit`, `CARDProbe`, `CARDProbeEx`, `CARDMountAsync`, `CARDUnmount`, `CARDCheck`, `CARDCheckAsync`,
  `CARDFormatAsync`, `CARDFreeBlocks`, `CARDGetSectorSize`, `CARDOpen`, `CARDClose`, `CARDCreate`, `CARDCreateAsync`,
  `CARDDelete`, `CARDDeleteAsync`, `CARDRenameAsync`, `CARDReadAsync`, `CARDWriteAsync`, `CARDGetStatus`,
  `CARDSetStatus`, `CARDSetStatusAsync`, `CARDSetAttributes`, `CARDSetAttributesAsync`, `CARDGetResultCode`,
  `CARDGetDiskID`, `CARDSetDiskID`, `CARDGetSerialNo`, `CARDGetUniqueCode`.
- **Matrices:** `PSMTXIdentity`, `PSMTXCopy`, `PSMTXConcat`, `PSMTXTranspose`, `PSMTXInverse`, `PSMTXRotRad`,
  `PSMTXRotAxisRad`, `PSMTXTrans`, `PSMTXScale`, `PSMTXQuat`, `PSMTXMultVec`, `PSMTXMultVecArray`, `PSMTXMultVecSR`,
  `PSMTXMultVecArraySR`, `PSVECDistance`, `C_MTXLookAt`, `C_MTXFrustum`, `C_MTXPerspective`, `C_MTXOrtho`,
  `C_MTXLightFrustum`, `C_MTXLightPerspective`.
- **VI:** `VIInit`, `VIConfigure`, `VIFlush`, `VIWaitForRetrace`, `VIGetRetraceCount`, `VIGetNextField`, `VISetBlack`,
  `VISetNextFrameBuffer`, `VISetPreRetraceCallback`, `VISetPostRetraceCallback`, `VIGetTvFormat`, `VIGetDTVStatus`.
- **SI:** `SIProbe`, `SIGetTypeAsync`, `SIGetStatus`, `SIGetResponse`, `SIIsChanBusy`, `SISetCommand`, `SITransfer`,
  `SIEnablePolling`, `SIDisablePolling`, `SIRegisterPollingHandler`, `SIUnregisterPollingHandler`,
  `SIRefreshSamplingRate`.
- **DVD:** `DVDInit`, `DVDOpen`, `DVDClose`, `DVDChangeDir`, `DVDReadPrio`, `DVDReadAsyncPrio`, `DVDCancel`,
  `DVDGetCommandBlockStatus`, `DVDGetTransferredSize`, `DVDGetDriveStatus`, `DVDCheckDisk`, `DVDGetCurrentDiskID`.
- **EXI:** `EXILock`, `EXIUnlock`, `EXISelect`, `EXIDeselect`, `EXIImm`, `EXIImmEx`, `EXIDma`, `EXISync`,
  `EXISetExiCallback`, `EXIGetType`.
- **AR and ARQ:** `ARInit`, `ARAlloc`, `ARGetBaseAddress`, `ARGetSize`, `ARQInit`, `ARQPostRequest`,
  `ARQRemoveRequest`.
- **PAD:** `PADInit`, `PADRead`, `PADReset`, `PADRecalibrate`, `PADSetSpec`, `PADControlMotor`.
- **AI:** `AIInit`, `AIInitDMA`, `AIStartDMA`, `AIRegisterDMACallback`.
- **DSP:** `DSPInit`, `DSPAddTask`, `DSPSendMailToDSP`, `DSPCheckMailToDSP`.
- **GBA:** `GBAInit`, `GBAGetProcessStatus`, `GBAJoyBootAsync`.
- **PPC:** `PPCSync`.

## Upstream

The decompilation names 19 of the SDK's functions `Dolphin_`, and the SDK's sources `#define` the SDK's name to it,
such as `#define PADRead Dolphin_PADRead` in `pad/Pad.c`. In seven cases a function of the game, in CRI's middleware,
holds the SDK's name: six of them are exactly as long as the SDK's function of that name, which is how a matcher by
size named them.

| SDK name | The game's function under it | Its unit |
|---|---|---|
| `ARAlloc` | CRI's `ADXT_ExecFsSvr` (0x803C58C8) | `audio/AdxFsServer.cpp` |
| `ARStartDMA` | ADX header decoding (0x803C4910) | `audio/AdxHeader.cpp` |
| `__DVDPrepareResetAsync` | ADX header decoding (0x803C46DC) | `audio/AdxHeader.cpp` |
| `GXFlush` | CRI's sound code (0x803C0018) | `unk/TLobby_803BFE50.cpp` |
| `EXIGetID` | CRI's sound code (0x803C0BE8) | `unk/TLobby_803BFE50.cpp` |
| `DVDReadPrio` | CRI's sound code (0x803C1668) | `unk/TLobby_803BFE50.cpp` |
| `SIGetTypeAsync` | CRI's `cvFsFinish`, by its comment (0x803CFD2C) | `unk/text_803CE568.cpp` |

On a host the glue defines the SDK's name, so the game's function would define it a second time, and the game's
calls by a `Dolphin_` name would reach nothing. The change:

- gives each of the seven game functions a name of its own: CRI's where its unit's evidence names it, and a
  placeholder with its address otherwise, such as `sub_803C4910`, in its unit, its header and every call (in
  `audio/` and MusyX's runtime header);
- gives the 19 SDK functions their SDK names back: the `#define` lines go, and every call by a `Dolphin_` name in the
  game's code becomes a call by the SDK's name;
- updates `symbols.txt` to the new names;
- puts `si.h` and `os/OSSerial.h` inside `extern "C"`, as the SDK's other headers are, so a C++ unit's calls reach
  the glue's C names (`os/OSAudioSystem.h` declares nothing);
- types as `uaddr` the main-memory addresses the SDK's headers hold in `u32`, as Animal Crossing's headers type them:
  `ARQRequest`'s `owner`, `source` and `dest`, the same parameters of `ARQPostRequest`, `ARQCallback`'s parameter and
  `AIInitDMA`'s start, and the game's own prototypes of them in `QuestDownloadServer.h`, `TAdWarningBaseGC_8032CE1C.cpp`,
  `TNowLoading.cpp` and MusyX's runtime header. MusyX's second prototype of `ARQPostRequest`, on its own request
  type, is left for step 12;
- declares in the SDK's headers the functions the game calls that none declares: GBA's public declarations move from
  the private `gba/__gba.h` to a new `dolphin/gba.h`, and `mtx.h` gains `C_MTXFrustum` and `PSMTXMultVecArray`. The
  game's units use these in place of the prototypes they wrote where they call them, and the GBA unit's wrapper of
  `GBAInit` becomes `void (void)`, as the SDK's is.

`C_MTXLightFrustum` stays declared in the game only: the game calls it with eight floats, `transT` missing, so on
the console it takes whatever `f9` holds. The SDK's prototype would need a ninth argument and other bytes. The glue
defines it as the SDK does; on a host the missing argument is the caller's register too.

Each of these keeps every object the same bytes, and is a commit of its own.

The bytes don't change, only names: built clean, the DOL is the same bytes and every unit still matches in full in
objdiff's report. The objects differ only in the renamed symbols' names, which a check of each object's code and
data sections with its symbol names left out shows. The changes are commits on `osp` in Project OSP's `decomp/`.

Done 2026-11-20, five commits on `osp`, bffae113c..e63a74323: `fcc86592d` (the seven), `aa13f1585` (the 19),
`62447960b` (C linkage), `e856b62a5` (`uaddr`), `e63a74323` (declarations). Each object compares the same but for
names, and upstream's `tools/check_pr.py` passes on the series against bffae113c: the DOL's SHA-1 holds, no
regressions, 26 renamed functions, and all 2,448 units link exact. OSP's pin moved there in 3be4925, its shadow of
`dolphin/types.h` keeping the port's side. pso-decomp took the series as #343, squash-merged as 1fd561eae, its tree
the same as e63a74323's.

Building the glue against the headers found three more, each a commit on `osp` after `osp` merged master
(69d1eafa3), each changing no object's bytes:

- `d0bfc41d5`: `card.h`'s sub-headers declare the CARD functions with `s32` and `u32`, as `card.h` does, not `long`
  and `unsigned long`, which are the same types under CodeWarrior but wider on a 64-bit host, where the two
  declarations conflict;
- `e00c5c185`: `vi.h` declares `struct _GXRenderModeObj` before `VIConfigure`, since `gx/GXStruct.h` includes `vi.h`
  before it defines the structure, so in C the parameter named a structure of its own;
- `59ec9b76c`: `os/OSSerial.h` declares SI's functions with `si.h`'s types, as `card.h`'s sub-headers now do.

A fresh tree at 59ec9b76c builds every object and the DOL the same bytes as before them. They wait on `osp` for a
second pull request.

## sonarlib

### `kits/dolphin_sdk`

A kit in C11, the library `sonar_kit_dolphin_sdk` exported as `sonar::kit_dolphin_sdk`, on `kits/dolphin_os`, `kits/vi`, `kits/pad`,
`kits/card` and core's `os`, `mem`, `fs`, `audio` and `log`. One source file per SDK library: `os.c`,
`os_alloc.c`, `dvd.c`, `card.c`, `vi.c`, `pad.c`, `si.c`, `exi.c`, `ar.c`, `ai.c`, `dsp.c`, `gba.c`, `mtx.c` and
`ppc.c`. Each defines its library's functions under the SDK's names, with C linkage, and keeps no state another reads.

The SDK's names are the SDK's ABI, not sonarlib's: they are not prefixed `sl_` and no sonarlib header declares them.
A port's game code declares them through its decompilation's own SDK headers. The glue declares, in a private
header, the host layouts of the SDK structures it reads or writes: `DVDFileInfo` and `DVDCommandBlock`,
`CARDFileInfo` and `CARDStat`, `ARQRequest`, `OSCalendarTime`, `GXRenderModeObj`'s fields VI reads, and the heap and
context objects. Each keeps the SDK's field order, with pointers and callbacks at the host's width.

How each library works:

- **OS.** The objects on `kits/dolphin_os` (D41): threads, message queues, mutexes, alarms and interrupts.
  `OSInit` creates main memory through the kit at the desc's size, or takes the main memory the port created, binds
  the calling thread as the main game thread at the SDK's main priority, and the arena is the kit's. The time base
  is the kit's: the console's bus clock over four, 40,500,000 ticks a second. Heaps follow the SDK's allocator, in C
  on the arena: first fit, 32-byte alignment, coalescing on free, so a game that fills a heap fills it where the
  console's did. The caches, `LCEnable` and
  `PPCSync` do nothing. The scheduler's lock only counts, and `__OSReschedule` does nothing: core `os` already
  hands over to a more urgent thread where it can, so a game's disable, change a priority, enable sequence does not
  hold the scheduler. Contexts hold no registers: the glue keeps the last one set per thread, in a table of 32, for
  `OSGetCurrentContext`, and a thread's own is its `OSThread`'s first field. Interrupt context counts as the thread
  it interrupted. The sound and progressive modes are the kit's, on its settings. `OSResetSystem` repeats the SDK's
  pass that is not final until every reset function is ready, a millisecond's sleep between rounds, runs the final
  pass with interrupts disabled, then the kit's reset; the reset button reads released. `OSLink` links no module:
  it logs the module's id once and returns `FALSE` (step 15 takes the game's one module). `OSReport` writes whole
  lines to `log`, `SL_INFO` on the channel `os`; `OSPanic` logs and stops the program.
- **DVD.** On the disc's package, as the porting model's platform glue says: the desc's mount, listed once into a
  table sorted by path, a file's entry number its index. A mount holding an extracted disc, `sys/boot.bin` and
  `files/`, has `files/` as its root and `boot.bin`'s first 32 bytes as the disc's ID; any other mount is the root,
  its ID zeros and a warning. A read copies the bytes when it is issued. A synchronous read returns at once; an
  asynchronous one is queued as the drive queued them, and the disc's interrupt completes one block a run, in
  interrupt context, then calls its callback: in deterministic mode at the next dispatch, and without core `os`
  before `DVDReadAsyncPrio` returns. The status functions are a dispatch point in deterministic mode, so a game
  that polls them finishes. The drive is ready, the disk checked, and `DVDCancel` calls the block's callback with the
  SDK's canceled result. Every DVD function runs `DVDInit` first if no one has. The glue keeps up to eight files
  open, so the port unmounts the disc only after the SDK's shutdown.
- **CARD** on `kits/card`'s cards, slot by slot: the SDK's results are the kit's, which keep the SDK's numbers.
  `CARDInit` starts the kit for the disc's game and maker codes, in the console's font encoding, on the save store
  at `user:saves`, or on a store in memory, with a warning, when that cannot be opened; a kit the port started is
  used as it is, and left running. An asynchronous call's callback runs in interrupt context. The serial number is
  the kit's card serial (`sl_memcard_get_serial`), its four big-endian words XORed as the SDK's were. The disk ID
  `CARDSetDiskID` sets is kept per slot, and its codes become the slot's owner in the kit
  (`sl_memcard_set_owner`), so the slot's calls find, create and change that game's files, as the SDK's disk ID
  did. The unique code is the FNV-1a hash of the card's name, the part of the kit's serial that stands for the
  flash ID.
- **VI** on `kits/vi`, **PAD** on `kits/pad` (D44). `VIInit` starts the video kit with the desc's TV format when the
  port has not. `VIConfigure` gives the kit the render mode's frame buffer; the next field alternates on an
  interlaced mode. `PADInit` starts the pad kit, the first time, reading the view the desc's `pad_tick_view` names,
  so a port sets the pad kit up through the desc and does not call `sl_pad_init` itself, which `PADInit`'s would
  replace.
- **SI.** A channel where `kits/pad` reads a controller probes as the SDK's standard controller, and every other
  channel as none. No device answers a transfer or a command: a transfer completes at once with the SDK's
  no-response error, its callback in interrupt context after `SITransfer` returns. The polling mask keeps the SDK's
  arithmetic; polling handlers are kept, up to the SDK's four, and never called.
- **EXI.** No device on any channel: `EXILock` and `EXISelect` fail, `EXIGetType` finds none, and the transfers
  never begin. A game reads that as a console without a modem or a broadband adapter.
- **AR and ARQ.** ARAM as host memory, 16 MB, allocated from the bottom as `ARAlloc` did; addresses in it stay the
  console's offsets. An ARQ request copies at once, and its callback runs in interrupt context after
  `ARQPostRequest` returns, the high queue's before the low's; as in the SDK, the request's priority field is not
  stored. `ARQRemoveRequest` takes back a request whose callback has not run.
- **AI.** On `audio`'s frame: each block `AIInitDMA` gives is one audio frame, taken in interrupt context, and its
  callback sets the next. Two voices play the block's interleaved samples to the main bus. `AIStartDMA` starts
  `audio` when the port has not; audio the port started has a frame callback of its own, so the blocks never
  advance, which the glue logs once.
- **DSP.** The mailboxes and the task list. What answers them is a microcode a kit registers
  (`sl_dolphin_sdk_set_dsp`): a task mail goes to the SDK's task handler in interrupt context, which answers as the
  SDK's does, and other mail waits for `DSPCheckMailFromDSP` and `DSPReadMailFromDSP`. With none, the DSP takes no
  task and sends no mail.
- **GBA.** No GBA on any channel. `GBAJoyBootAsync` checks its arguments as the SDK's does, and also refuses a NULL
  program and one shorter than 0xB0 bytes, with the same result, 4.
- **Matrices.** In C, each function computing in the order the console's code does, so a paired-single
  multiply-add stays one rounding through `fmaf`.

### `sonar/dolphin_sdk/sdk.h`

The kit's set-up, in sonarlib's C API (D50):

```c
typedef struct sl_dolphin_sdk_desc {
    uint32_t main_memory_size;  /* 0: the console's 24 MB */
    uint32_t aram_size;         /* 0: the console's 16 MB */
    const char* disc;           /* the disc package's mount, such as "game:"; NULL: "game:" */
    uint32_t tv_format;         /* the SDK's VI_NTSC to VI_EURGB60 */
    int32_t pad_tick_view;      /* PADInit's pad kit: nonzero reads the tick's view, 0 the retrace's */
} sl_dolphin_sdk_desc;

SL_API sl_result sl_dolphin_sdk_init(const sl_dolphin_sdk_desc* desc);
SL_API void sl_dolphin_sdk_shutdown(void);
SL_API sl_result sl_dolphin_sdk_set_dsp(const sl_dolphin_sdk_dsp* microcode);
```

A NULL desc takes every default, as the other kits' set-ups do. `sl_dolphin_sdk_init` keeps the desc, once, before
the game's `OSInit`; it refuses a main memory under 24 MB or past 64 MB and an ARAM past 16 MB. The SDK's own init
functions start the kits they rest on, as the console's started the hardware: `OSInit` main memory, `VIInit` the
video kit, `PADInit` the pad kit and `CARDInit` the card kit, each using a kit the port started instead.
`sl_dolphin_sdk_shutdown` stops what they started and forgets every SDK object the glue holds.
`sl_dolphin_sdk_dsp` is a table of callbacks a kit fills: a task added, a mail sent to the DSP, and a poll for mail
from it.

### `sonar/dolphin_sdk/layout_check.h`

A header a port includes after its decompilation's SDK headers, in one unit of its tests. For each structure the
glue reads, it asserts at compile time that the game's declaration has the glue's size and each field's offset,
named by the SDK's field names. A port whose SDK version lays out a structure otherwise fails to build that test.

### `sl_port.py sdk`

Lists the SDK functions a port's game calls that the glue does not define. It reads the manifest's `[sdk]` table,
the SDK's units by pattern, and the decompilation's split and symbol files to name the SDK's functions, then the
game's sources for calls, and prints `missing <name> <uses>` for each the glue lacks and `ok <count>` at the end.
It exits non-zero if any is missing. GX's functions are left out while a manifest lists them in `[sdk] later`.

### sonarlib's other files

`kits/CMakeLists.txt` adds the kit, and sonarlib's install exports it as the other kits are. `decisions.md` gains D53,
and `architecture.md` lists the kit and makes rule 4's exception for it: the glue rests on the SDK's own kits, and no
kit rests on it.

`kits/card` gains two calls the CARD library needs: `sl_memcard_set_owner`, the game and maker codes a slot's file
calls act for, and `sl_memcard_get_serial`, a mounted card's serial. `sl_port.py`'s reader of the decompilation's
symbols keeps a function whose address a label shares: Phantasy Star Online's `symbols.txt` puts
`__RAS_OSDisableInterrupts_begin` at `OSDisableInterrupts`' address, and the label had replaced the function, so the
census counted 181.

## Project OSP

- `port.toml`'s `[sdk]` table: the SDK's units (the patterns `leave_out` names for the SDK), and GX in `later`.
- `CMakeLists.txt` links `sonar::kit_dolphin_sdk` into `osp_game`.
- A shadow of `dolphin/hw_regs.h`, of the portability kind: the decompilation places the hardware's register arrays
  at their addresses with CodeWarrior's `: address`, which a host does not parse. The shadow declares them
  `extern` and defines them nowhere, so a unit that reads the hardware's registers fails to link; none that the
  glue replaces is compiled.
- `include/libc/math.h` declares C's `float sqrt(float)` under a pragma that quiets its clash with the builtin, so
  the layout test builds without warnings.
- The pin at 59ec9b76c, moved by `./osp update` with its gate passing, and the tests below.

## Tests

sonarlib, in the `unit` tier:

- `kit_dolphin_sdk_os`: heaps created, filled, freed and coalesced at the SDK's addresses for a fixture arena;
  threads, queues, mutexes and alarms through the SDK's names; `OSTicksToCalendarTime` against values computed by
  hand from the SDK's arithmetic; reset functions in priority order.
- `kit_dolphin_sdk_dvd`: a fixture package opened by path and entry number, read synchronously and asynchronously,
  a directory changed, a missing file refused.
- `kit_dolphin_sdk_card`: a card in a temporary store probed, mounted, a file created, written, read, renamed and
  deleted, the disk ID and serial read back.
- `kit_dolphin_sdk_devices`: SI's probes against `kits/pad`'s channels, EXI and GBA finding nothing, ARQ copies and
  their callbacks, AI's blocks on `audio`'s frame in deterministic mode, the DSP with a fixture microcode and with
  none.
- `kit_dolphin_sdk_mtx`: each matrix function on fixed inputs against the same arithmetic in double precision, to
  the last place where the console's order allows, and exactly where its result is exact (identities, translations,
  scales, a transpose and a copy). Bit for bit against the console is step 17's.
- `tools_port` gains `sl_port.py sdk` on the fixture port.

Project OSP:

- `osp_sdk_layout`: one unit of the decompilation's SDK headers and `layout_check.h`, built.
- `osp_sdk_calls`: a unit that calls each of the 182 functions, declared by the decompilation's headers, linked
  against the glue, that runs a short sequence on a fixture package and a card store in memory: `OSInit`, a heap, a
  thread and a queue, a file read, a card mounted and a sector written and read back, a retrace, a pad read, an ARQ
  copy and a matrix product. Eleven of the functions no header a host compiles declares: the game declares them
  itself, or the SDK's umbrella `os.h` does, which a host cannot compile. The test declares those with the SDK's
  signatures, and step 7 cleans the game's.
- `osp_sdk_census`: `sl_port.py sdk` on the port finds nothing missing.

## Proof

- pso-decomp, built clean at the change: the DOL the same bytes, every unit matched in full, and the objects the same
  but for the renamed symbols' names.
- In Project OSP's checkout, `./osp update` moves the pin and its gate passes, and `./osp test` passes with the three
  tests above.
- sonarlib's `dev` preset passes with the kit's tests, and `check-tests` with them registered.
- Reported: how many of `osp_game`'s units compile, against step 5's 1,796.

Done 2026-11-20. pso-decomp, built clean at 59ec9b76c: every object and the DOL the same bytes as at e63a74323. The
pin moved there with its gate passing, and `./osp test` passes all 8, `osp_sdk_layout`, `osp_sdk_calls` and
`osp_sdk_census` among them (OSP 9566686). The kit's six tests and `dev`'s gate pass. 1,847 of `osp_game`'s 2,276
units compile, against step 5's 1,796.

## What it leaves out

- **GX** (80 functions, 652 uses): the SDK's GX units compiled for the host on the glue's sink are step 10's, to boot
  to the title; the GX calls in the game's files moved to seams, through Ninja's kit, step 11's.
- **The keyboard** on SI (step 13), and the modem and broadband adapter on EXI, whose drivers the network's step
  replaces at their seam (step 14).
- **MusyX's DSP microcode** (step 12's `kits/musyx`), and the module `OSLink` would load (step 15).
- **Animal Crossing's port** moving onto the kit and the SDK functions only it calls (M7's step 1d).
- **The fused multiply-adds' audit** (step 16): the matrices use `fmaf` where the console's code fuses, without
  zkit's audit.
- **Linking the whole game** (step 7): the glue resolves the SDK's names, not the game's own. The game's own
  prototypes of the eleven functions `osp_sdk_calls` declares, and the SDK's umbrella `os.h`, whose CodeWarrior
  placements a host does not parse, are step 7's too.
- **MusyX on the glue** (step 12): MusyX's own `OSCachedToPhysical` subtracts the console's base, which a host's
  address must not lose; `salInitDsp` waits for a microcode's answer, which only step 12's kit gives; that kit
  reaches ARAM through an accessor the glue does not have yet; and in deterministic mode core `os` delivers no
  interrupt left pending when interrupts are enabled again, so MusyX's ARAM uploads, posted with interrupts off and
  then waited for, would hang there.
- **Audio the port starts itself**: the desc has no audio settings, and AI's blocks advance only on audio the glue
  started.

## Documents

- [roadmap.md](../roadmap.md): step 6's row.
- [steps/README.md](README.md): step 6's row.
- [decisions.md](../decisions.md): D53.
- [porting-model.md](../porting-model.md): the platform glue's paragraph names `kits/dolphin_sdk` (when built).
