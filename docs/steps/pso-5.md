# Step 5: The casts and the calls made clean upstream

After this step, the decompilation's game code passes no address through a 32-bit integer and calls no function by
its CodeWarrior name, and the console's build still makes the same objects. On a 64-bit host its units compile apart
from what step 4 leaves and steps 6 and 7 add, and its calls link to the functions a host's compiler names its own way.

Every change is in pso-decomp, upstream, and keeps the match. The port gains two lines. The census of 2026-11-20
([step 4](pso-4.md)), compiled for x86-64 with the console's types at fixed width:

- **Casts from a pointer to a 32-bit integer.** 8,630 sites, 8,353 in the game's code, which C++ rejects: `(s32)this`
  passed to a function, `(u32)p + n`, a pointer stored in an `s32`. Most are m2c's: parameters, locals, fields and
  returns of type `s32` that carry addresses.
- **Casts from an integer to a pointer.** 7,619 sites in the game's code, which compile and lose the upper half of an
  address that went through the integer.
- **Calls by mangled name.** 2,792 names that the code spells as CodeWarrior mangles them, such as
  `VecCopy__FP3VecPC3Vec` (529 uses), `__ct__7TObjectFP7TObject` (417), `__nw__7TObjectFUl` (362) and
  `__dl__7TObjectFPv` (204), with a prototype of its own in each file that uses them: 18,870 uses in 1,040 files. They
  name C++ functions and members that a host's compiler mangles otherwise, so on the host they do not link. The 1,571
  functions the source defines under their mangled names link as they are and stay.

It has two parts:

- upstream, in pso-decomp, commits on `osp` in Project OSP's `decomp/`, after step 4's;
- in Project OSP, the shadowed `types.h` defines the address types pointer-wide, and the pin moves.

sonarlib's code does not change.

## Upstream

Each commit keeps the match: built from a clean tree, all 2,449 objects and the DOL are the same bytes as before it.
A site whose fix would change an object is left as it is and listed in As built, for step 7's overrides.

### The address types

`include/types.h` gains the address types Animal Crossing's decompilation has
([porting-model.md](../porting-model.md), 64-bit and endianness):

```c
/* An integer that holds an address: 32 bits on the console, a pointer's width in a port. */
typedef u32 uaddr;
typedef s32 saddr;
```

On the console they are `u32` and `s32`, the same types under other names, so code and mangled names do not change.

### The casts

A value that holds an address is typed for what it is:

- **A pointer where it is used as one.** A local, a static, a C function's or a file-local function's parameter or
  return that carries an address takes its pointer type, and its casts go.
- **`uaddr` or `saddr` where it is used as an integer.** Arithmetic and comparisons on an address, `(u32)p + n` and
  `(s32)p < (s32)q`, cast to `uaddr` or `saddr`. A field or global that holds an address as an integer takes `uaddr`
  or `saddr`, which widens it in the port only.
- **A C++ member's parameters and return keep their symbol's types.** CodeWarrior's mangled name records them, so an
  `s32` that carries an address becomes `saddr` and a `u32` `uaddr`: the same `long` on the console, pointer-wide on
  the host. A member whose symbol records a pointer takes that pointer type.

An integer cast to a pointer is fixed where the integer comes from, by the same rules. Constants cast to pointers, the
console's hardware, are step 6's.

### The calls

A call of a function or member by its mangled name, or its address taken by that name, becomes a call of the function
as the headers declare it, and the file's own prototype for it goes:

- a member: `obj->f(...)`, or `T::f(...)` for a static member, the class's header gaining the member where it lacks it;
- a free C++ function: its name, from its header, such as `VecCopy(dst, src)` from `pso/system/vector.h`;
- `__nw__` and `__dl__`: `T::operator new(n)` and `T::operator delete(p)`, or `new` and `delete` expressions where the
  object's construction follows;
- `__ct__` and `__dt__` called from a constructor or destructor written as a function: the class's constructor and
  destructor, with base initializers, so the compiler emits the calls;
- `__vt__` arrays of function addresses written by hand: the class's virtual functions, so the compiler emits the
  table.

A call whose arguments are cast to fit the file's prototype takes the declared parameters' types, without the casts.

## Project OSP

### The shadowed `types.h`

`include/types.h`, the shadow, takes the upstream lines by `./osp update`'s merge and defines the address types as the
host's:

```c
typedef uintptr_t uaddr;
typedef intptr_t saddr;
```

### The pin

`./osp update` moves the pin to the last commit on `osp`, merging the shadow, and runs the gate.

## How it is built

The work is wide: about 5,900 functions in about 1,100 files. It is built in parallel, by up to five workers, each in
a worktree of Project OSP's `decomp/` and each on its own directories of `src/pso`, so no two edit the same unit. A
header two workers both need is edited by one and taken by the other. Each worker's commits are proven one by one, as
above, then rebased in order onto `osp`, and the whole is proven again built clean. The step is built over as many
sessions as it takes; each session's commits go onto `osp` as they are proven.

## Tests

No new tests: what the step changes is proven by the match and the measure below.

## Proof

- pso-decomp, built clean at the last of step 4's commits and at each of this step's: every object and the DOL the
  same bytes.
- In Project OSP's checkout, `./osp update` moves the pin and its gate passes, and `./osp test` passes.
- sonarlib's `dev` preset passes; only its documents change.
- Reported, not gated: the casts from pointers to 32-bit integers that a host's C++ compiler rejects, the mangled names
  without a definition in the source, and how many of `osp_game`'s units compile, each against the census. The step
  is done when the first two are zero apart from the sites listed in As built.
- **As built** (2026-11-20, the reference host):
  - The first session's 19 commits on `osp`, 1307c5e47 (the address types) to e78c89943, each built clean on a RAM
    disk after the one before it: every one of the 2,449 objects and the DOL the same bytes as at step 4's
    cd1d5080b. Five workers built them, each on its own directories: a first pass over the calls by mangled name in
    every directory, and the casts in `enemy`, `ui`, `player`, `object`, `camera`, `map` and `render`.
  - Project OSP at 7dd9913: the pin at e78c89943, the shadowed `types.h` with the address types, its gate and `./osp
    test` passing (step 4's As built).
  - Against step 4's cd1d5080b, compiled for x86-64 with only the port's headers:
    - the casts a host rejects, 21,014 to 13,771: 12,323 to 8,553 of an integer to a pointer, 8,444 to 4,971 of a
      pointer to a 32-bit integer in C++, and C's 247 unchanged. By directory, `ui` 6,260 to 1,226, `enemy` 2,193 to
      722, `object` 2,318 to 1,988, `player` 1,819 to 1,509; `boss`, `unk`, `network`, `quest`, `npc`, `technique`,
      `weapon`, `effect`, `item`, `system`, `audio` and MusyX's not started;
    - the mangled names used without a definition, 3,275 names in 19,166 uses to 3,235 in 17,754;
    - `osp_game`'s units that compile, 725 to 847 of 2,277.
  - The second session's 71 commits on `osp`, 400fc2a8b to 78c420282, each built on a RAM disk after the one before
    it and the last built clean: every object and the DOL the same bytes. Five workers took every directory of the
    game's code, the shared headers each directory owns first; then the declarations and definitions across
    directories were made to agree, prototype by prototype, so that a host's compiler sees the same types the console's
    does.
  - Project OSP at 654b252: the pin at 78c420282, its gate and `./osp test` passing.
  - Against the same census, at 78c420282:
    - the casts a host rejects, 13,771 to 2,946: of an integer to a pointer 8,553 to 2,047, of a pointer to a 32-bit
      integer in C++ 4,971 to 899, and C's 247 to 0. By directory, `object` 1,147, `enemy` 341, `player` 323, `ui`
      238, `unk` 187, `effect` 159, `technique` 139, `boss` 99 (from 2,722), and under 70 in each of the rest;
    - the mangled names used without a definition, 3,235 names in 17,754 uses to 3,220 in 17,319. Of those uses, 7,004
      are the files' own prototypes, which go with their calls; 4,935 are calls; 5,380 take an address, most of them
      in `__vt__` arrays and `create` tables written by hand (step 7);
    - `osp_game`'s units that compile, 847 to 1,360 of 2,277.
  - What keeps a site as it is, found so far:
    - **A rename (step 7).** A constructor or destructor written as a function under a placeholder name, such as
      `TNeedleShoot__ct`, that calls `__ct__`, `__dt__` or writes `__vt__`: about 148 in `enemy`, 600 in `boss`,
      `effect`, `technique` and `item`, and 353 in `ui`. Factories' `create` tables, and `test_flag_4c`'s 131 uses.
      A real constructor would change the symbol.
    - **A header another directory owns.** A worker left a call whose header was another's: `TObjPlayer.h`'s return
      types, `TLobby.h`, `TCameraCtrl.h`, `TObjCityMainWarp.h`'s `forward_trade_action_default` (216 uses),
      `TObjChara.h`, `BmlResource.h` and `NinjaUtil.h`. The next session takes them one header at a time.
    - **A type the object records.** A parameter of `int` that carries an address keeps it: `saddr` is `long`, which
      mangles as `l`, not `i`. A header's `u8`, `s16` or `u16` parameter, where the file's own prototype took `int`,
      adds an `extsh` or `clrlwi` at the call, so those calls keep their prototypes.
    - **A structure read at a raw offset** (step 8). A field retyped wider that code also reads through `*(s32 *)&f`
      would be read by half on a host: such a field widens with its reads, or stays.
    - **A virtual member's parameters and returns**, such as `TObjChara::get_pos(s32)` and `TWindowDD::update(s32)`,
      which every override would have to follow.
    - **A unit outside the console's build**, which no build proves: 46 sites in `ui`.
    - **A declaration and a definition in two directories that must change together**, which the third session took:
      `play_persistent_sound`, `load_gvm_texture_file`, `check_value_equals`, `TObjFish::set_global_param` and
      `get_fish_count`, and the parameters that `TObjPlayer.h`, unk's `TLobby_80132ED0.h`, `TUnk_804F01A8.h` and
      `TUnk_804D1818.h`, system's `BmlResource.h` and enemy's `TWindowSubTradeMain.h` declared `s32`.
    - Two widenings to revisit: `record_local_damage_if_enabled`'s damage and `load_projection_tex_matrix`'s
      rotation are `saddr` because integers reach them through `void *` prototypes; typing those prototypes is the
      clean fix.
  - What the sessions found about the console's compiler, for the sessions after them: a virtual member that the
    code calls directly by its mangled name becomes `obj->T::f()`, which keeps the call direct; `s32` to `saddr` and
    `u32` to `uaddr` never change an object; `int` to `saddr` can, even on an `extern` global
    (`multiplay_texture_f512_handle` in `TAdGameStartGC.cpp`).
  - The third session's 52 commits on `osp`, 78c420282 to cc0f4010e, each built on a RAM disk after the one before
    it and the last built clean: every object and the DOL the same bytes. Five workers took the calls by mangled name
    and the pairs the second session left, `ui/window`; the rest of `ui`; `boss` and `enemy`; `player`, `object` and
    the directories they share; and `unk`, `quest`, `network`, `npc`, `audio` and `system`. A worker could declare a
    member a class lacked in its header, non-virtual and with the types its mangled name gives, and edit the one
    signature line of a definition it retyped in another worker's directory. Then the file-scope prototypes of 191 C
    functions were widened to their definitions' `saddr` and `uaddr`, and the protocol's packet given its union's size,
    which a host's C++ takes for a flexible array.
  - Project OSP at 9c15111: the pin at cc0f4010e, its gate and `./osp test` passing. Its 1040971 names the game's
    `main`, which returns nothing and which C++ on a host takes for the program's, `osp_game_main` in the game's units:
    a port's change, not pso-decomp's, as Animal Crossing's port names its own.
  - Against the same census, at cc0f4010e:
    - the casts a host rejects, 2,946 to 2,054: of an integer to a pointer 2,047 to 1,374, of a pointer to a 32-bit
      integer in C++ 899 to 680. By directory, `object` 931, `enemy` 245, `player` 225, `ui` 128, `effect` 104,
      `technique` 81, `unk` 70, and under 50 in each of the rest;
    - the calls by mangled name, 4,939 to 4,092: of members and functions 4,282 to 3,447, of `new` and `delete` 29 to
      17; the 564 constructors' and the 64 of `TObject.h`'s helpers stay (step 7);
    - the mangled names used without a definition, 3,220 names in 17,319 uses to 3,074 in 16,148. The count is a
      little high: a definition written on one line, such as `get_mode__11TCameraCtrlFPv`'s, is not found;
    - `osp_game`'s units that compile, 1,360 to 1,651 of 2,277, about 165 of them by Project OSP's name for `main`.
  - What keeps a site as it is, found in the third session:
    - **An address taken of a local** and passed as `(saddr)&local` to a parameter widened from `s32`: CodeWarrior
      then keeps the address in a register across the call, and the object changes. Such a call keeps its cast.
    - **An `int` parameter whose callers are in other directories** (459 sites in `player` and `object`), and an
      integer returned by a call (142): each goes with a declaration in another directory, one function at a time.
    - **A field a structure's raw offsets also read** (114 in `player` and `object`): widened only after every unit
      of the console's build is compiled with it, as `TObjMotion.h`'s `texlist`, which `DarkGunner.cpp` reads at its
      offset, showed.
  - What the third session found about the console's compiler: a function with no `return` can still have to keep
    its `s32`, as `TLobby__sub_8034C1D0`, whose object changes as `void`; dropping a `(void *)` between casts, or
    comparing a function pointer to 0 without its cast (`cmplwi` becomes `cmpwi`), can change one; `count * 4` becomes
    `count * sizeof(uaddr)` in an allocation's size without a change, and a host then allocates its pointers' width.
  - The fourth session's 81 commits on `osp`, 6665632db to d51cbeb64, each built on a RAM disk after the one before
    it and the last built clean: every object and the DOL the same bytes. First the casts at the calls of the C
    functions the third session widened; then five workers took their directories again: `ui/window` and `quest`;
    the rest of `ui` and `npc`; `object` and `player`; `enemy`, `boss`, `item` and `weapon`; and `unk`, `network`,
    `technique`, `effect`, `audio`, `system`, `camera`, `map` and `render`. Each could now change, in any directory,
    the signature lines of a function it retyped and the casts at its calls, `s32` to `saddr` and `u32` to `uaddr`
    only, and a field only where every unit that includes its header compiled the same. Last, the file-scope
    prototypes of 9 functions, in 27 places, were widened to their definitions' `saddr`.
  - Project OSP at 8b12018: the pin at d51cbeb64, its gate and `./osp test` passing.
  - Against the same census, at d51cbeb64:
    - the casts a host rejects, 2,054 to 1,449: of an integer to a pointer 1,374 to 947, of a pointer to a 32-bit
      integer in C++ 680 to 502. By directory, `object` 690, `enemy` 230, `player` 168, `effect` 59, `ui` 56, `unk`
      50, `boss` 41, and under 30 in each of the rest;
    - the calls by mangled name, 4,092 to 3,436: of members and functions 3,447 to 2,801, and of `TObject.h`'s
      helpers 64 to 54, where a call through the object built the same; the 564 constructors' and the 17 of `new`
      and `delete` stay (step 7);
    - the mangled names used without a definition, 3,074 names in 16,148 uses to 2,904 in 15,024;
    - `osp_game`'s units that compile, 1,651 to 1,716 of 2,277; none that compiled before fails.
  - What keeps a call by mangled name as it is, at the end of the fourth session (about, by the workers' lists):
    - **Step 7's renames**, about 710: constructors, destructors, `new`, `delete`, `test_flag_4c` and `TObject.h`'s
      helpers; and about 390 calls of a name the source defines under its mangled name, which go with that
      definition.
    - **Another number of arguments than the member takes**, about 750: the decompiler's registers carried through a
      file's prototype. The function's own signature is cleaned first, one at a time.
    - **No object to call through**, or an integer as the object, about 470. A call such as
      `((TWindowCtrl *)(saddr)client_id)->f()` would say an address is passed where the game passes an id: three
      such commits were built the same and not taken.
    - **A call that would change the object**, about 850: a member's `bool`, `u8` or `s16` return or parameter that
      the caller widens, a `void` member whose caller reads the result, or a header whose inclusion renumbers the
      unit's labels; and about 90 calls of a static member with an object.
  - What keeps a cast as it is, beside the third session's reasons: every cast of a pointer to a 32-bit integer left
    stores the address in an `s32` or passes it to one, so each goes with the field or parameter that receives it.
    Among them:
    - the texture lists `load_gvm_texture_file` fills, kept in `static s32 *` tables sized in the console's bytes
      and given to `TObjMotion.h`'s `texlist`, which `TObjPlayer_802E6CA8.cpp` clears as `*(u32 *)&texlist`: a
      layout for step 8;
    - global data declared `int`, such as `item_nj_chunk_buffer_table`, which `int` to `saddr` would change;
    - three cursors in `network`'s C (`NetworkThreadRuntime.c`, `PppIpcp.c`, `PppLcp.c`), now `uaddr`, whose
      addresses reach `read_803FA664` and `read_80400F1C`, which still take `u32 *`: the next session widens them
      with `ppp_buffer_read`'s parameters.
    - `TBoss2DeRolLe.cpp`'s member definitions after its `extern "C"` block, which a host's C++ finds outside the
      class's namespace: 14 errors with one cause.
  - What the fourth session found about the console's compiler:
    - a cast from a `char` pointer straight to an integer takes a temporary that renumbers the unit's labels;
      `(saddr)(void *)p` does not;
    - sites the same one at a time can change the object together, by scheduling, so each commit is proven whole;
    - an `saddr` where the original compares unsigned gives `cmpwi` for `cmplwi`: such a value is `uaddr`;
    - a member function defined inside an `extern "C"` block cannot call the C functions declared in that block;
      a prototype under its real name inside one takes C linkage, so it goes at file scope outside;
    - converting some of a file's calls to a name and not others changes the order of its symbols, so a file's calls
      to one name convert together;
    - including a large header such as `TLobby.h`, `TItemData.h` or `TObjPlayer.h` can renumber a unit's labels
      through its anonymous unions; such a call keeps its file's prototype.
  - The fifth and last session's 59 commits on `osp`, d51cbeb64 to 1e62a2507, each built on a RAM disk after the one
    before it and the last built clean: every object and the DOL the same bytes. Eight workers took `ui/window`; the
    rest of `ui` and `npc`; `object`; `player`; `enemy`; `boss`, `quest`, `camera`, `map` and `render`; `unk`,
    `network`, `audio`, `system` and MusyX; and `effect`, `technique`, `item` and `weapon`. Each checked its sites one
    unit at a time against the build with zkit's `try`, then listed every site it left with its reason and the step
    that takes it. Among what they made clean: the calls with no object where the original's `r3` already holds one,
    the network cursors with `read_803FA664`, `read_80400F1C` and `ppp_buffer_read`, `TBoss2DeRolLe.cpp`'s members
    (its `extern "C"` block closed before them), and the texture lists `load_gvm_texture_file` fills, now `uaddr`
    tables sized `n * sizeof(saddr)`.
  - Project OSP at 0adf63f: the pin at 1e62a2507, its gate and `./osp test` passing.
  - Against the same census, at 1e62a2507:
    - the casts a host rejects, 1,449 to 913: of an integer to a pointer 947 to 580, of a pointer to a 32-bit integer
      in C++ 502 to 333;
    - the calls by mangled name, 3,436 to 3,193: of members and functions 2,801 to 2,558; the 564 constructors', the
      54 of `TObject.h`'s helpers and the 17 of `new` and `delete` stay;
    - the mangled names used without a definition, 2,904 names in 15,024 uses to 2,839 in 14,603;
    - `osp_game`'s units that compile, 1,716 to 1,796 of 2,277; none that compiled before fails.
  - **The sites left**, which the step leaves to the steps named, by the workers' lists (about 4,100 rows; a row can
    be counted under two kinds):
    - **Step 7, renames and declarations**, about 2,900:
      - calls passing another number of arguments than the member takes, about 860: the decompiler's registers
        carried through a placeholder's prototype, and free functions named as one-argument members. The callee's
        name and signature are cleaned first, and the calls follow;
      - constructors, destructors, `new`, `delete` and `TObject.h`'s helpers called by name, about 690;
      - calls of a name the source defines under its mangled name, about 340, which go with that definition;
      - members or classes no header declares, and headers whose inclusion conflicts, about 150; a `void` member whose
        caller uses the result, or an `int` return, about 140; parameter types that disagree, about 100;
      - casts: factories' `create` tables that hold functions as integers, about 220; and integers declared `int`
        (which `saddr` would mangle otherwise), returned as `int`, or passed as ids where a pointer is declared, about
        280.
    - **No object to call through, or an integer as the object**, about 360: step 7 where the name is wrong, step 8
      where the object comes from an integer field.
    - **Step 8, layout**: about 320 casts where an integer field, a global or a raw offset holds an address, and the
      75 calls through such a field.
    - **Step 6, the SDK**: about 30 calls and 40 casts at the SDK's parameter types.
    - **Calls that change the object** under any spelling, about 490: a member's `bool`, `u8` or `s16` return or
      parameter the caller re-extends, a header that renumbers the unit's labels, a static member called with an
      object. Step 7's overrides take the ones the port needs.
  - What the fifth session found about the console's compiler:
    - a member called through an object whose header narrows its return adds a `clrlwi` or `extsh` the original
      lacks, so a call by mangled name that returns `s32` can only become the member's call when the member is
      declared `s32` too;
    - a member that ignores `r3` and is called through no object is a static member in all but its declaration, and
      the declaration changes only with every caller;
    - the extra registers a placeholder prototype passes are often set by the caller for another reason, so passing
      the member's real count can drop an instruction: such a call stays until its name is cleaned.
  - Step 5 is done: what a host rejects and the mangled names left are the sites above, each with the step that takes
    it.

## What it leaves out

- **The SDK's glue** (step 6), with the constants cast to the console's hardware addresses.
- **The structures read at raw offsets**, typed tables and `new` sized in the console's bytes (step 8). A raw offset
  that a call's cleanup reaches is cleaned with it.
- Names: a function keeps its placeholder name, and the source's own mangled definitions stay.

## Documents

- [roadmap.md](../roadmap.md): step 5's row, the status line.
- [steps/README.md](README.md): step 5's row.
