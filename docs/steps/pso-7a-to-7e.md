# Project OSP steps 7a to 7e: every unit compiles and links on a 64-bit host

An overview of a group of Project OSP's steps. Their rows are in the table of steps in
[roadmap.md](../roadmap.md#its-steps), and each step's spec is a file of its own beside this one.

These steps were one row of the table, "Every unit compiles and links on a 64-bit host: C for the functions only in
assembly, CodeWarrior's runtime helpers in sonarlib, the portability edits, and the middleware not yet on a kit
stubbed at its seam", its proof specified later. Step 6 ended with 1,847 of `osp_game`'s 2,276 units compiling. The
row became five steps, 7a to 7e, each specified in a document change of its own before it starts.

## What was found

The census of 2026-11-21 built `osp_game` at Project OSP's c62bebd, its decompilation pinned at `osp` 59ec9b76c,
going on past every failure (`ninja -k 0`). It sorted each error by kind. Then it took every name the compiled
objects use that nothing defines: not the game's objects, MSL's, sonarlib's libraries, or the host's C and C++
libraries.

- **429 units fail to compile, with 2,083 errors.** By kind, a unit counted once under each kind it has:

  | Kind | Errors | Units | Units with no other kind |
  |---|---|---|---|
  | A cast a host rejects: an integer to a pointer, or a pointer to a 32-bit integer | 973 | 212 | 102 |
  | Declarations: conflicting linkage or types, a name declared twice or nowhere, a call with another count of arguments, a member no header declares | 549 | 211 | 117 |
  | A function declared to return a value that has a path without one | 200 | 100 | 31 |
  | Others | 119 | 41 | 11 |
  | CodeWarrior's `asm` functions | 110 | 11 | 5 |
  | The SDK's umbrella `os.h`, whose CodeWarrior placements a host does not parse | 49 | 6 | 2 |
  | A `const` dropped | 46 | 3 | 2 |
  | `powf` declared against `sonar/legacy_libm.h`'s | 20 | 19 | 10 |
  | `vfunc_83`'s overrides | 17 | 14 | 5 |

- **The assembly is 32 functions and five words, in 13 units.** Four are MusyX's chorus and reverb; the others are
  the game's matrix stack, vectors, colors, tables, its chunk models' vertex transforms, and `LaunchDol`. Two of
  them, in `text_803E2F28.cpp`, have a C version under `#else` that a host compiles. It was written by hand beside
  the assembly and never matched, and one of the two holds an SDK name, `GXSetVtxAttrFmtv`. The five words are
  `LaunchDol`'s last, its registers restored and its return. A unit boundary at 0x8042E9FC cut them from it, so the
  next unit holds them as a function of their own, `pad_03_8042E9FC_text`.
- **Six units fail on one diagnostic of GCC's.** `TObjFish`, `TObjLight_803DF220`, `TObjPlayer_803E21B8`,
  `TObjPlayer_803E2810`, `text_803E2D70` and `text_803E2F28` each declare a union, like the SDK's `PPCWGPipe`,
  whose members are named `u8`, `u16`, `s16`, `u32` and `f32`. A name that changes its meaning inside a class is
  ill-formed with no diagnostic required: CodeWarrior and Clang take it, and GCC rejects it, 22 errors, unless
  `-Wno-changes-meaning` is given.
- **4,175 names are missing at link, in 13,541 uses:**

  | What the name is | Names | Uses |
  |---|---|---|
  | Defined by a unit that does not compile yet | 3,234 | 11,698 |
  | Defined in the source under CodeWarrior's mangling, which the host's callers do not use | 543 | 1,070 |
  | Defined, but with another signature than its callers' declaration | 168 | 248 |
  | A class's vtable written by hand as a `__vt__` array | 134 | 134 |
  | RTTI and vtables of classes whose key function nothing defines | 46 | 223 |
  | CodeWarrior's runtime and MSL's helpers: `__construct_array`, `__construct_new_array`, `__register_global_object`, `__ptmf_null`, `__cvt_fp2unsigned`, `__upper_map` and four more | 10 | 41 |
  | GX, the SDK's library that step 6 left out | 35 | 48 |
  | TRK's `GetTRKConnected` and `TRKCloseFile`, and `vj_encode` | 3 | 3 |
  | The linker's own, `_GLOBAL_OFFSET_TABLE_` and `__dso_handle`, which a program's link defines | 2 | 76 |

## What is decided for all five

- **Upstream first, cleaned the developer's way.** A fix that keeps the match goes into pso-decomp, on `osp` in the
  port's `decomp/`, as steps 4 to 6 did. It is made as the developer cleans pso-decomp:
  - by zkit's lanes (`zkit-clean-source`): one evidence rule fixing a category everywhere, not a file at a time;
  - under the decomp contract's rules: a unit made from boundary evidence, a C name defined under `extern "C"` in
    its owner, a declaration once in its owner's header, classes before members and no vtable written by hand, and
    names from evidence, each rename changing every spelling at once (`zkit contract decomp`);
  - proved by object identity: every object the same but for the renames intended (`zkit objects --compare`), no
    function, link or data range lost (`zkit progress --since session --check`), no category of
    `zkit quality --since` going up, and `zkit hygiene` clean;
  - committed as `zeroz <zeroz@none.cx>`, the developer's name on pso-decomp's cleanup, one short line a commit with
    no body;
  - reported as the developer reports cleanup: matched data, exact functions, linked units and total units on
    master and on the branch, and the quality debt with its largest drops by category. Upstream's
    `tools/check_pr.py` passes on the series.
- **Up to six workers at once.** A lane that spans many units runs as up to six zkit workers in parallel, each on
  units no other holds, each proving its own objects before the step merges them, with one tree build at a time.
- **Only what a host needs.** The roadmap's rule holds: names, folds and the like are made only where a host needs
  them. A fold mends a boundary that cuts a function's assembly from it; a rename takes a name the port defines
  elsewhere away from a function that is not that name's.
- **The port's edits for the rest.** What cannot keep the match is an override in Project OSP of the portability
  kind, one function a file (`./osp new <address> portability`).
- **Generic things in sonarlib.** The console's instructions a C fallback needs, CodeWarrior's runtime helpers under
  CodeWarrior's names written for a host, and a census tool for these steps' proofs. Nothing in sonarlib is the
  console's code.
- **The boundary with step 8.** 7c fixes every cast a host rejects, step 5's about 320 casts of an integer field, a
  global or a raw offset that holds an address among them, by typing what holds the address as the pointer it
  holds. Step 8 keeps the raw offsets that compile but read the wrong bytes at a host's widths.
- **Each step reports the census.** The units that compile and the names missing at link, against the census
  above, by `sl_port.py census`, which 7a adds.

## The steps

**7a: the functions only in assembly,** specified in full in [Step 7a](pso-7a.md), and done on 2026-11-21. Upstream,
the five words that a boundary cut from `LaunchDol` built only for CodeWarrior, where a fold was planned
([as built](pso-7a.md#as-built)), the game's function at 0x803E3110 given a name of its own, C tried for three, and
the 13 units' other errors fixed where the match keeps. In sonarlib, the console's instructions the fallbacks need
that `legacy_fp.h` and `legacy_math.h` lack, `-Wno-changes-meaning`, the override locator taking an `asm` function
whole, and `sl_port.py census`. In Project OSP, the C fallbacks as overrides, line for line against the assembly, and
`LaunchDol` reported unsupported. The 13 units compile, and the union's six lose its errors.

**7b: declarations, linkage and returns upstream** ([its spec](pso-7b.md)). The 549 declaration errors by zkit's
lanes:
- each C name under `extern "C"` in its owner;
- each declaration once, in its owner's header;
- the members and classes no header declares;
- the calls whose count of arguments the callee's declaration does not take, its name and signature cleaned
  first.

Also:
- the 200 missing returns, each function declared as its body returns, or returning what its callers read;
- the 46 dropped `const`s;
- `powf`, MSL's declared as `sonar/legacy_libm.h`'s;
- `vfunc_83`'s overrides;
- the SDK's umbrella `os.h` through a shadow of the portability kind;
- the eleven SDK prototypes the game writes itself, which step 6's `osp_sdk_calls` had to declare, replaced by
  the SDK's headers;
- the other 119.

The step's proof is that no unit fails for any kind but the casts.

**7c: the casts upstream** ([its spec](pso-7c.md)). The 973 casts a host rejects, in 212 units. Each is fixed by
typing what holds the value:
- an address held in an integer becomes `uaddr`, `saddr` or the pointer it is, step 8's 320 among them;
- the factories' `create` tables that hold functions as integers become tables of functions;
- ids passed where a pointer is declared get the parameter's real type.

Every unit compiles at its end.

**7d: the link names upstream, and CodeWarrior's runtime in sonarlib** ([its spec](pso-7d.md)). By zkit's lanes:
- the 543 names the source defines in CodeWarrior's mangling become the members and functions they are, every
  call following;
- the 168 signatures made one;
- the 134 `__vt__` arrays become classes with virtual functions;
- the 46 classes' key functions defined, so their RTTI and vtables are emitted.

In sonarlib, CodeWarrior's runtime helpers the game calls, under CodeWarrior's names, written for a host. In
Project OSP, CodeWarrior's static initializers (`__sinit_` functions) run as the host runs a unit's. The proof is
that every name the game defines resolves.

**7e: the program links** ([its spec](pso-7e.md)). GX's 35 names stubbed at the seam in Project OSP's `seam/`
until steps 10 and 11, each logging once that it draws nothing. TRK's two and `vj_encode` too. `osp_game` links into
a program with no name undefined. Running the game is step 10's.
