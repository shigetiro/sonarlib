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
left to steps 10 and 11 ([What it leaves out](#what-it-leaves-out)).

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
`dolphin/types.h` keeping the port's side.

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
  `OSInit` creates main memory through the kit, binds the calling thread as the main game thread at the SDK's main
  priority, and the arena is the kit's. The time base is the kit's: the console's bus clock over four, 40,500,000
  ticks a second. Heaps follow the SDK's allocator, in C on the arena: first fit, 32-byte alignment,
  coalescing on free, so a game that fills a heap fills it where the console's did. The caches, `LCEnable` and
  `PPCSync` do nothing. Contexts hold nothing the host needs: the glue keeps the last one set per thread for
  `OSGetCurrentContext`. The sound and progressive modes are the kit's, on its settings. `OSResetSystem`
  runs the reset functions in their priority order, then the kit's reset; the reset button reads released. `OSLink` links no module: it logs the module's name once and returns
  `FALSE` (step 15 takes the game's one module). `OSReport` writes to `log`; `OSPanic` logs and stops the program.
- **DVD.** On the disc's package, as the porting model's platform glue says: mounted once, listed into a table sorted
  by path, a file's entry number its index. Reads complete at once; an asynchronous read calls its callback before
  it returns, and the command block is idle. The drive is ready, the disk checked, `DVDCancel` completes, and the
  disc's ID is the package's.
- **CARD** on `kits/card`'s cards, slot by slot: the SDK's results are the kit's, which keep the SDK's numbers.
  The serial number is the kit's card serial; the disk ID a card is set to and the unique code are the glue's, per
  slot.
- **VI** on `kits/vi`, **PAD** on `kits/pad` (D44). `VIConfigure` gives the kit the render mode's sizes; the next field
  alternates on an interlaced mode.
- **SI.** A channel where `kits/pad` reads a controller probes as the SDK's standard controller, and every other
  channel as none. Transfers and commands complete at once with no reply; polling handlers are kept and never called.
- **EXI.** No device on any channel: `EXILock` and `EXISelect` fail, `EXIGetType` finds none, and the transfers
  never begin. A game reads that as a console without a modem or a broadband adapter.
- **AR and ARQ.** ARAM as host memory, 16 MB, allocated from the bottom as `ARAlloc` did; addresses in it stay the
  console's offsets. An ARQ request copies at once, and its callback runs in interrupt context after
  `ARQPostRequest` returns.
- **AI.** On `audio`'s frame: each block `AIInitDMA` gives is one audio frame, taken in interrupt context, and its
  callback sets the next. Two voices play the block's interleaved samples to the main bus.
- **DSP.** The mailboxes. What answers them is a microcode a kit registers (`sl_dolphin_sdk_set_dsp`); with none,
  the DSP takes no task and sends no mail.
- **GBA.** No GBA on any channel.
- **Matrices.** In C, each function computing in the order the console's code does, so a paired-single
  multiply-add stays one rounding through `fmaf`.

### `sonar/dolphin_sdk/sdk.h`

The kit's set-up, in sonarlib's C API (D50):

```c
typedef struct sl_dolphin_sdk_desc {
    uint32_t main_memory_size;  /* 0: the console's 24 MB */
    uint32_t aram_size;         /* 0: the console's 16 MB */
    const char* disc;           /* the disc's package, mounted by the port */
    uint32_t tv_format;         /* the SDK's VI_NTSC, VI_PAL or VI_MPAL */
} sl_dolphin_sdk_desc;

SL_API sl_result sl_dolphin_sdk_init(const sl_dolphin_sdk_desc* desc);
SL_API void sl_dolphin_sdk_shutdown(void);
SL_API sl_result sl_dolphin_sdk_set_dsp(const sl_dolphin_sdk_dsp* microcode);
```

A NULL desc takes every default, as the other kits' set-ups do. `sl_dolphin_sdk_init` starts the kits the glue rests
on that the port has not started; `OSInit` and the SDK's other init functions then find them running.
`sl_dolphin_sdk_dsp` is a table of callbacks a kit fills: a mail sent to the DSP, and a poll for mail from it.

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

## Project OSP

- `port.toml`'s `[sdk]` table: the SDK's units (the patterns `leave_out` names for the SDK), and GX in `later`.
- `CMakeLists.txt` links `sonar::kit_dolphin_sdk` into `osp_game`.
- The tests below.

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
  against the glue, that runs a short sequence on a fixture package and a temporary card store: `OSInit`, a heap, a
  thread and a queue, a file read, a card mounted and a file written, a retrace, a pad read, an ARQ copy and a matrix
  product.
- `osp_sdk_census`: `sl_port.py sdk` on the port finds nothing missing.

## Proof

- pso-decomp, built clean at the change: the DOL the same bytes, every unit matched in full, and the objects the same
  but for the renamed symbols' names.
- In Project OSP's checkout, `./osp update` moves the pin and its gate passes, and `./osp test` passes with the three
  tests above.
- sonarlib's `dev` preset passes with the kit's tests, and `check-tests` with them registered.
- Reported: how many of `osp_game`'s units compile, against step 5's 1,796.

## What it leaves out

- **GX** (80 functions, 652 uses): the SDK's GX units compiled for the host on the glue's sink are step 10's, to boot
  to the title; the GX calls in the game's files moved to seams, through Ninja's kit, step 11's.
- **The keyboard** on SI (step 13), and the modem and broadband adapter on EXI, whose drivers the network's step
  replaces at their seam (step 14).
- **MusyX's DSP microcode** (step 12's `kits/musyx`), and the module `OSLink` would load (step 15).
- **Animal Crossing's port** moving onto the kit and the SDK functions only it calls (M7's step 1d).
- **The fused multiply-adds' audit** (step 16): the matrices use `fmaf` where the console's code fuses, without
  zkit's audit.
- **Linking the whole game** (step 7): the glue resolves the SDK's names, not the game's own.

## Documents

- [roadmap.md](../roadmap.md): step 6's row.
- [steps/README.md](README.md): step 6's row.
- [decisions.md](../decisions.md): D53.
- [porting-model.md](../porting-model.md): the platform glue's paragraph names `kits/dolphin_sdk` (when built).
