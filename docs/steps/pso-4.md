# Step 4: The declarations made ready upstream

After this step, the decompilation's declarations are ones a 64-bit host's C and C++ compilers accept, and the
console's still build the same objects. What is left for a unit to compile is in its code: the casts between
pointers and 32-bit integers, and the calls by mangled name (step 5), and the SDK's glue (step 6).

Every change is in pso-decomp, upstream, and keeps the match. The port gains one line. On 2026-11-20, with the
console's types at fixed width, 197 of the 2,277 units of `osp_game` compile. The census of that day:

- **Layout asserts.** About 2,690 in 1,297 files, `typedef char X[cond ? 1 : -1]`. 1,837 of them fail on the host, where
  pointers are 8 bytes. With them left out, 656 units compile.
- **Members declared twice.** 28 in 22 headers, a `static` declaration beside the `virtual` or plain one, which
  CodeWarrior took as one function and C++ rejects. `TWindowSubStatusDisp.h`'s four alone give 892 errors.
- **Declarations that disagree.** About 400 of the game's own declarations of the C library's functions, in about 190
  files, conflict with the host's headers, as do those of MSL's math (seven units, and MusyX's runtime headers) and
  two units' of the SDK's memory card functions. A union used as a base, two overrides whose return types differ
  from their base's, and an alignment on a parameter, C++ rejects.
- **The FIFO and the clocks.** Ten of the game's files write the graphics FIFO at `0xCC008000` through types of
  their own, and eleven read the bus or core clock at `0x800000F8` or `0x800000FC` by address. On the host each is a
  cast of a constant to a pointer, and the port's SDK glue can give the SDK's names a meaning but not those
  addresses.

It has two parts:

- upstream, in pso-decomp, four commits on `osp` in Project OSP's `decomp/`, one for each item above;
- in Project OSP, the shadowed `types.h` defines the layout asserts' macro empty, and the pin moves.

sonarlib's code does not change.

## Upstream

Each commit keeps the match: built from a clean tree, all 2,449 objects and the DOL are the same bytes as before it.
A site whose fix would change an object is left as it is, for the step that changes the code around it, and listed
in As built. The commits follow step 3's on `osp` and go upstream with them ([step 2](pso-2.md#upstream)).

### The layout asserts

`include/types.h` gains a macro:

```c
/* Checks the console's layout at compile time. A port, whose layouts differ, defines it empty. */
#define LAYOUT_ASSERT(name, cond) typedef char name[(cond) ? 1 : -1]
```

Each assert becomes a use of it, with its name and condition as they are:

```c
typedef char TBoss4Thanks_size[(sizeof(TBoss4Thanks) == 0x54) ? 1 : -1];
LAYOUT_ASSERT(TBoss4Thanks_size, sizeof(TBoss4Thanks) == 0x54);
```

The eight macros that headers define for their own asserts, such as `ZAKO_OFFSET` in `TBoss4Zako.h` and
`NET_DISPATCH_OFFSET` in `NetworkDispatch.h`, expand to `LAYOUT_ASSERT`. An assert written over two lines becomes one
use. The macro expands to the typedef it replaces, which emits no code, so every assert, those that pass on the host
among them, checks the console's build as before. The porting model leaves size assertions out of a port
([porting-model.md](../porting-model.md), Types and compiler rules), and the port's `types.h` does.

### Members declared twice

Of each pair, the `static` declaration goes:

- `static void render()` beside `virtual void render()`, and `run_task` likewise, in 20 headers: the boss and demo
  classes from `TBoss1DragonDemo.h` to `TObjBoss8DemoRoom.h`, `TItemReverseTechPart2.h`, `TLevelSelect.h`,
  `TNECFontEORFunction.h` and the front end's `TAdBackGC.h` to `TAdStorySelectGC.h`;
- `TWindowSubStatusDisp.h`'s `static void vt14()` to `vt18()`, whose addresses its own pointers to members take.

`TWindowSubSymbolChatPartsSet.h` declares two functions that the console tells apart: `static int
get_parts_entry(int)` and `void get_parts_entry(s32)`, `Fi` and `Fl` in their symbols. On the host `s32` is `int`. The
second is declared and defined on `long`, the type its symbol names, which is `s32` on the console.

### Declarations that disagree

- **The C library's functions.** A game file's own declaration of a function of `<string.h>`, `<stdio.h>` or
  `<stdlib.h>`, such as `s32 memset(void *, int, int);`, goes, and the file includes the header, the stand-in in
  `include/clib` ([step 2](pso-2.md#upstream)). The same for `QuestDownloadServer.h` and MusyX's
  `musyx_runtime_a.h` and `musyx_runtime_b.h`.
- **MSL's math.** The seven units that declare `acos`, `asin`, `atan`, `pow` or `log` themselves, and MusyX's
  runtime headers, which declare `powf`, include the SDK's `<libc/math.h>` instead. `TObjPlayer_803DF7A8.cpp`'s
  `static inline` `fabs` of its own goes for the header's `fabs` (step 3's As built lists them).
- **The SDK's functions.** The two units that declare the memory card's functions themselves include
  `<dolphin/card.h>`.
- **A union as a base.** `TProtocol.h`'s `flex_packet` is a union, and `packet` derives from it. It becomes a struct
  holding an anonymous union of the same members, so `pkt` and `bytes` are named as before.
- **Overrides.** `TBoss5Gryphon.h` and `TObjEneDf2Bringer.h` declare `vfunc_83` returning `void` where their base
  returns `s32`. Each takes its base's type, or its base the override's, as the bodies show.
- **An aligned parameter.** `request_network_info_load`'s `buffer` loses its `__attribute__((aligned(32)))`, which C
  has no meaning for on a parameter, in `NetworkInfoRequests.h`, `NetworkInfoRequests.cpp` and `text_803F3BF8.cpp`.

A call whose arguments disagree with the header's prototype, such as MusyX's `powf` of three, keeps the arguments the
console's object passes. Where the header's declaration would change the object, the site is listed and left.

### The FIFO and the clocks

- **The FIFO.** The writes to `0xCC008000`, through the files' own `WGPipe` and `Pipe` types or a cast, become writes
  to the SDK's `GXWGFifo` from `<dolphin/gx/GXVert.h>`, and the types go: `TObjPlayer_803E2810.cpp`,
  `TObjPlayer_803E21B8.cpp`, `TObjPlayer_80083594.cpp`, `TObjPlayer_803E5470.cpp`, `TObjLight_803DF220.cpp`,
  `TObjBoss2Tunnel_803E2BAC.cpp`, `TParticleCtrl_803E29FC.cpp`, `TWindowSubStatusDisp_803DEE6C.cpp` and
  `text_803E2D70.cpp`.
- **The clocks.** `*(u32 *)0x800000F8` becomes `OS_BUS_CLOCK` and `*(u32 *)0x800000FC` `OS_CORE_CLOCK`, from
  `<dolphin/os.h>`, and `OS_BUS_CLOCK / 4` `OS_TIMER_CLOCK` where the code divides it so: in `NetworkRuntime.c`,
  `NetworkThreadRuntime.c`, `TPlayerBattleCtrl4P.cpp`, `TLobby_8023F734.cpp`, `TLobby_801C25B4.cpp`,
  `text_803CFEA0.cpp` and MusyX's `hw_dolphin.c`. The files' own declarations of the clocks go:
  `GcrnaStream.cpp`'s `OS_CORE_CLOCK` macro, and the `__OSBusClock` declared at its address in `hw_dspctrl.c` and
  `QuestDownloadServer.h`.

## Project OSP

### The shadowed `types.h`

`include/types.h`, the shadow of kind `portability`, takes the upstream line by `./osp update`'s merge and defines
the macro empty:

```c
#define LAYOUT_ASSERT(name, cond)
```

A use is then an empty declaration, `;`, which C++11 and the host's C compilers accept at file and class scope.

### The pin

`./osp update` moves the pin to the last of the four commits on `osp`, merging the shadow, and runs the gate.
`port.lock` takes the shadow's new base. `./osp` and `CMakeLists.txt` do not change.

## Tests

No new tests: what the step changes is proven by the match and the measure below. `osp_headers` still proves every
unit preprocesses without reaching a stand-in, now with the headers the step includes.

## Proof

- pso-decomp, built clean at ce8c46474 and at each of the four commits on `osp`, in a worktree of Project OSP's
  `decomp/`: every object and the DOL the same bytes.
- In Project OSP's checkout, `./osp update` moves the pin and its gate passes, and `./osp test` passes `osp_check`,
  `osp_status`, `osp_headers`, `osp_libm_check` and `osp_math`.
- `./osp status` counts as step 3's: 2,449 units, 144 left out, three shadowed headers.
- sonarlib's `dev` preset passes; only its documents change.
- Reported, not gated: how many of `osp_game`'s 2,277 units compile, against step 3's 197, and the errors left by
  kind.
- **As built** (2026-11-20, the reference host):
  - Three commits on `osp`, not four. The FIFO and the clocks are not built (below).
    - e361ffaa8, the layout asserts: 2,690 asserts in 1,297 files spelled `LAYOUT_ASSERT`, and the eight macros of
      their own, from `ZAKO_OFFSET` to `TRADE_MESSAGE_OFFSET`, expanding to it.
    - e8198b2c9, the members declared twice and what C++ rejects, in 30 files.
    - cd1d5080b, the C library's headers, in 194 files.
  - pso-decomp, built clean at each of the three commits in a worktree of Project OSP's `decomp/`, and cd1d5080b
    again with step 5's commits on a RAM disk: every one of the 2,449 objects and the DOL the same bytes as at
    ce8c46474.
  - Project OSP at 7dd9913, built against sonarlib's c7d7635 through `SONARLIB_DIR`: `./osp update` moved the pin to
    step 5's last commit, e78c89943, its one conflict in `include/types.h` resolved, and its gate passed. `./osp test`
    passes `osp_check`, `osp_status`, `osp_headers`, `osp_libm_check` and `osp_math`. `./osp status` counts as step
    3's: 2,449 units, 144 left out, three shadowed headers.
  - sonarlib's `dev` preset: 99 of 99 tests pass at c7d7635, which fixes `sl_port.py update --resolved` on the
    folder its conflicts' message names, `.sl_port/update`: the update emptied it before reading the resolved files.
    `tools_port` tests it.
  - `osp_game` at cd1d5080b: 725 of its 2,277 units compile, against step 3's 197, with 22,529 errors (67,789 at step
    3): 12,323 casts of an integer to a pointer, 8,444 casts of a pointer to a 32-bit integer in C++ and 247 in C,
    311 on the game's `void main(void)` through the header that declares it (step 6), 290 declarations whose linkage
    conflicts, and 141 functions that end without returning a value.
  - Where it differs from the spec:
    - **An aligned parameter.** The attribute stays, spelled `ATTRIBUTE_ALIGN_PARAM(32)`, which pso-decomp's
      `types.h` defines as the attribute and the port's defines empty: without it, CodeWarrior gives `buffer` another
      home in the frame and the objects change.
    - **A union as a base.** `packet` becomes a union itself, with `flex_packet`'s members: a struct holding an
      anonymous union changes the numbering of the units' local labels (`@NNN`), and the objects change.
    - **Overrides.** `vfunc_83` is left in `TBoss5Gryphon.h` and `TObjEneDf2Bringer.h`. CodeWarrior gives a virtual
      whose return type differs from its base's a slot of its own, 0x1A4 in both tables, so it overrides nothing, and
      either return type changes the tables. It needs a name of its own, step 7's.
    - **The C library's functions.** Of the 387 declarations the census found, 338 go. Left are the other 49 and
      three it missed:
      - `TAdSinglePlyChrSelectGC_801FBF54.cpp`'s 42: the header's `memset`, on `size_t`, changes
        `save_online_character`'s registers and labels;
      - `atoi` in `ModemRuntime.cpp`, `NetworkInfoCodec.cpp` and `TTcpSocket.cpp`, `strtoul` in `Mfci.cpp`,
        `vsprintf` in `TLobby_803D0DEC.cpp`, `text_803D31A4.cpp` and `text_803D853C.cpp`, and `sscanf` in
        `TAdEnterSerialAccessGC.cpp` and `TAdEnterBaseGC.cpp`: `include/clib`'s headers lack them;
      - `QuestOpcodeHandlers.cpp`'s `strlen` of two arguments, which the object passes.

      `include/clib/string.h` and the SDK's `libc/string.h` share the guard `_STRING_H_`, so a unit that reaches
      `dolphin/types.h` includes `<string.h>` first.
    - **MSL's math.** Not built: three of step 3's 22 units, `TBoss5GryphonLightningWing_80324CEC.cpp`,
      `TDuelEffectString.cpp` and `TChCrLoadAfsTextureReq.cpp`, compile after their own declarations take MSL's
      types; 19 units keep 22 errors. The SDK's `libc/math.h` declares none of `acos`, `asin`, `atan`, `atan2`,
      `pow` and `log`, gives `floor` C++ linkage, and including it changes objects: its inline `sqrtf` and `sqrt`
      add local statics and renumber the units' labels. `musyx_runtime_a.h`'s `powf` of three arguments is the one
      the objects call (14 units), and `TObjPlayer_803DF7A8.cpp`'s own `fabs` keeps `triangle_area`'s registers.
      They go to step 7, where every unit compiles.
    - **The SDK's functions.** Not built: `<dolphin/card.h>` changes `NetworkInfoLoader.cpp`'s object as `math.h`
      does and lacks `CARDGetUniqueCode`, `CARDGetDiskID` and `CARDSetDiskID`, and
      `TAdPlayerLoadGC_801E0C30.cpp` calls `CARDDelete` with a register its callers leave, which the SDK's
      two-argument prototype would change. They go to step 7 too.
    - **The FIFO and the clocks.** Not built: `<dolphin/gx/GXVert.h>` and `<dolphin/os.h>` reach `dolphin/types.h`
      and the SDK's `libc` headers, which change every object that includes them as above, though the DOL stays the
      same. Defining `PSO_SDK_COMPACT_MATH` around the include keeps some of them, but it is a bracket of the
      header's own, not a clean change. They go to step 6, with the SDK's glue that gives `GXWGFifo` and the clocks
      a host's meaning.
  - The step was built by five workers, each in a worktree of `decomp/` and on its own directories, as step 5 is
    ([pso-5.md](pso-5.md#how-it-is-built)). Their C library commits are one commit on `osp`.

## What it leaves out

- **The casts and the calls by mangled name** (step 5): about 20,700 casts between pointers and 32-bit integers, and
  the 2,792 names the code calls in their mangled form, with the prototypes each file declares for them.
- **The SDK's glue** (step 6): its headers' variables at fixed addresses (`os.h`'s, `hw_regs.h`'s, and `GXWGFifo`
  itself), and the game's `void main(void)`, which a host's `main` must not be.
- **Functions that end without returning a value** (133 errors), which the console's compiler allowed: step 7,
  where every unit compiles.
- **The structures read at raw offsets**, typed tables and `new` (step 8).
- The asserts' name: `static_assert` is C11's and C++11's, which CodeWarrior's front end lacks.

## Documents

- [roadmap.md](../roadmap.md): step 4's row, the status line.
- [porting-model.md](../porting-model.md), Types and compiler rules: the size assertions' row names Project OSP's
  `LAYOUT_ASSERT`.
- [steps/README.md](README.md): step 4's row.
