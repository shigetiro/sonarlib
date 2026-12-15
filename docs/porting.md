# Porting a game

This page is for a programmer who knows a decompiled GameCube game's code and wants to build it natively on sonarlib.
It covers how a port is laid out and built, where the game's code meets the library, and the rules that move the code
and its data to a 64-bit little-endian host. Read [Getting started](getting-started.md) first.

## Where a port lives

A port is a repository of its own. The decompilation is a git submodule in it, pinned to one commit, and the port
never edits its files, so the decompilation's matching build keeps working. sonarlib's source tree sits beside it and
the port's build adds it with `add_subdirectory`, because the porting helpers (`sl_port.py`, the CMake functions below
and the `sonar/dev/` API) are not in the installed package.

| Path | What it holds |
|---|---|
| `decomp/` | The decompilation, at its pin |
| `sonarlib/` | sonarlib's source tree |
| `port.toml`, `port.lock` | The manifest, and the pin and each edit's base, which `sl_port.py` writes |
| `seam/`, `override/`, `include/` | The port's replaced units, overridden functions and shadowed headers |
| `adapter/` | The platform glue: start-up, the loop, files and saves |
| `importer/` | The asset importer, a host program |

`sl_port.py` reads `port.toml`, `port.lock`, `override/` and `include/`. The other names are a convention.

### Edits

A port changes the game's code in three sizes. A replaced unit, named in `[units] replace`, compiles from the port's
own file. An overridden function or object is a file in `override/` holding its whole definition after a tag line;
the build compiles it inside the original's unit in place of the original, so it sees the unit's includes, statics and
macros. An object is one at file or namespace scope declared alone: a declaration that defines several is a replaced
unit's to change. A shadowed header is a copy under `include/`, at its include path, compiled in place of the
decompilation's.

```c
// sonar-override: main 0x80012345 portability
// sonar-shadow: portability
```

An override's tag names the module (the DOL or a REL), the function's or object's address, which finds the original
however upstream renames, splits or merges its file, and the edit's kind. A shadow's tag gives the kind alone. An edit
that keeps the match belongs upstream in the decompilation instead.

| Kind | For |
|---|---|
| `seam` | A call site of the console's API that moves onto sonarlib |
| `portability` | 64-bit and byte-order fixes, C for inline assembly, the console's integer and float results |
| `interpolation` | An owner hook at the game's draw dispatcher, or a snap at a cut ([What a port supplies](time-and-frames.md#what-a-port-supplies)) |
| `enhancement` | Something the port adds for the host, with a setting that turns it off |
| `change` | New or changed game behavior |

A rewrite pass changes the code by a rule instead, writing its edits into the build directory at every build, so they
follow upstream with nothing to carry. [64-bit and endianness](#64-bit-and-endianness) describes the passes.

### The manifest

```toml
[port]
name = "mygame"
prefix = "MG"

[decomp]
path = "decomp"
config = "config/GXXE01/config.yml"
configure = ["python3", "configure.py"]
include = ["include", "src"]
branch = "main"

[units]
replace = ["main/game/boot"]
leave_out = ["*/REL/executor"]

[gate]
command = ["python3", "gate.py"]
```

`port.toml` is written by hand, and unknown keys are errors. The prefix names the CMake variables `sonar_port_read`
sets, and `decomp.configure` is the command that writes the decompilation's `objdiff.json`. `gate.command` must pass
before `sl_port.py update` keeps a new pin. A `[units]` pattern that starts with `!` takes back what an earlier one
took, as in a `.gitignore`. `tools/port/slport/manifest.py` holds the whole schema.

### sl_port.py

`sl_port.py`, in sonarlib's `tools/port/`, needs Python 3.11, git and libclang's Python bindings. It takes the port's
root with `--port`, the current directory by default:

```sh
python3 sonarlib/tools/port/sl_port.py --port . status
```

| Command | What it does |
|---|---|
| `configure`, `rewrite` | Write the overlays, `sl_port.cmake`, each unit's file with its edits, and the passes' reports. The build runs both. |
| `check`, `lock` | Prove the decompilation is at the pin, unmodified, with each edit's base the lock's; write `port.lock` from its HEAD |
| `update` | Moves the pin, merging upstream's changes into each edit three ways, and keeps it only when the gate passes |
| `new`, `shadow`, `show` | Start an override or a shadow from the original's text, or print a function's or object's unit and definition |
| `status` | Prints the units' readiness and the edits by kind |
| `headers`, `libm`, `symbols`, `sdk`, `declarations`, `puns` | Checks, each described below where it applies |
| `census` | Builds past failures and lists the failing units, the undefined names and the static initializers that differ from the console's. ELF objects only. |

`update` also retires an edit that reads as its new original after the merge, and leaves conflicts in
`.sl_port/update` for `update --resolved`.

### The build

```cmake
cmake_minimum_required(VERSION 3.25)
project(mygame_port LANGUAGES C CXX)

add_subdirectory(sonarlib)
set(MG_REWRITE "")
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    list(APPEND MG_REWRITE host64)
endif()
list(APPEND MG_REWRITE layout convert)
sonar_port_read(PREFIX MG PORT "${CMAKE_CURRENT_SOURCE_DIR}" REWRITE ${MG_REWRITE})

add_library(mygame_game STATIC seam/boot.cpp)
sonar_decomp_add_units(mygame_game PREFIX MG ROOT "${MG_DECOMP_ROOT}" UNITS ${MG_PORT_UNITS} DROP_DEFINES MUST_MATCH)
target_include_directories(mygame_game PRIVATE ${MG_PORT_INCLUDE_DIRS})
target_link_libraries(mygame_game PRIVATE sonar::legacy sonar::kit_dolphin_sdk sonar::sonar)

add_executable(mygame adapter/main.c)
target_link_libraries(mygame PRIVATE mygame_game sonar::sonar)
```

`host64` runs on 64-bit hosts only. `layout` and `convert` run on every host, since the host's alignment moves fields
too and every host converts floats apart from the console.

`sonar_port_read` runs `sl_port.py configure` and sets variables under the prefix, such as `p_PORT_UNITS` and
`p_PORT_INCLUDE_DIRS`; `cmake/SonarPort.cmake` documents them all. With `REWRITE`, every unit compiles from the build's
overlay tree, which the target `p_rewrite` writes from `compile_commands.json`.

`sonar_decomp_add_units` compiles each unit with the original build's plain `char` signedness and macros, less those
`DROP_DEFINES` removes. A unit without a source, or in assembly, is an error: the port leaves it out or replaces it. A
port on CMake 3.28 or later sets `CMAKE_CXX_SCAN_FOR_MODULES` off for its own files, as the function does for the
game's, since the module scan has stopped Ninja builds on an assertion.

| Target | Who links it |
|---|---|
| `sonar::legacy` | The game's target, so its units compile with the console compiler's rules ([Types and compiler rules](#types-and-compiler-rules)). GCC and Clang only. |
| `sonar::kit_dolphin_sdk` | The game's target: it defines the SDK's functions ([The Dolphin SDK kit](#the-dolphin-sdk-kit)) |
| `sonar::kit_musyx` | The game's target, when the game links MusyX ([MusyX](kits-and-formats.md#musyx)) |
| `sonar::sonar`, or its modules | The seam files and the glue |
| `sonar::import` | The importer ([Assets and the importer](#assets-and-the-importer)) |

## The three seams

The game's code meets sonarlib at three kinds of seam: kits, game seam files and the port's platform glue. Only the
port's own files call sonarlib; the decompilation's files call no kit and no `sl_` function, and their SDK calls stay
as they are. sonarlib is not a GX translation, emulation or interpretation layer: both rendering seams call the render
module, directly or through a kit ([Seams, kits and the renderer](rendering.md#seams-kits-and-the-renderer)).

### Kits

Most of a game's console API use sits inside middleware the decompilation holds as source, such as emu64, JSystem,
JAudio and MusyX. A kit replaces that middleware's hardware-facing functions and leaves its logic alone: the port's
seam file substitutes the middleware's file, keeps its members and arithmetic, and hands the kit the values GX was
handed. The kit compiles display lists, shapes and model trees into the render module's meshes, textures and
materials once, found again by content, and records instances of them each tick. [Kits and formats](kits-and-formats.md)
describes each kit.

### Game seam files

A game file that calls GX directly, outside any middleware, is a seam file. The port substitutes its own, by a replaced
unit or an override, that describes the same drawing to the render module: a GX state block becomes a material made
once, and the draws use it by handle.

Display lists the game builds while it runs (GD, `GXCallDisplayList`) are data. A kit decodes them with the stateless
decoder in `formats/gc/gx` and records them as the render module's operations; they are never replayed as console
commands. sonarlib defines no GX function, so the port supplies the ones its list-building files call. The SDK's
other calls need no edit: they run through [the Dolphin SDK kit](#the-dolphin-sdk-kit).

### Materials

Each GX material becomes a classic material that the GPU sink compiles into shaders of its own; by design no material
is interpreted on the GPU. A general shader that interprets materials remains as a temporary fallback in the cases
[How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it) lists, and is planned for removal. A port must not
rely on it.

### Platform glue

The glue, by convention in `adapter/`, starts the library with `sl_init` and the game's ID, then the window system,
the renderer and the runtime, and runs the game's main loop on a game thread that waits for each tick
([Game-thread mode](time-and-frames.md#game-thread-mode)). It mounts the importer's package as `game:`, sets the
Dolphin SDK kit up before the game's first SDK call, gives kits what they need, such as emu64's memory ranges, and
records the frame's begin and submit where the game's frame begins and ends.

### The Dolphin SDK kit

`sonar::kit_dolphin_sdk` defines the SDK's OS, VI, PAD, CARD, DVD, AR, ARQ, AI, DSP and matrix functions once, under
their own names, on sonarlib's modules; [The Dolphin SDK kit](kits-and-formats.md#the-dolphin-sdk-kit) says what each
does. A port links it, defines none of these functions, and leaves the game's calls as they are. GX is not in it.

```c
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

sl_dolphin_sdk_desc sdk = {SL_SIZE(sl_dolphin_sdk_desc)}; /* 24 MB main memory, 16 MB ARAM, disc "game:" */
if (sl_dolphin_sdk_init(&sdk) != SL_OK)
    return 1;
```

`sl_dolphin_sdk_init` runs once, on the main thread, before the game's first SDK call; the SDK's own init functions
then start what they stand on. A port sets the pad kit up through the desc's `pad_tick_view`, not with `sl_pad_init`
([The SDK's PAD calls](windows-and-input.md#the-sdks-pad-calls)). One C unit of the port's tests includes
`sonar/kit/dolphin_sdk/layout_check.h` after the decompilation's SDK headers, so the build asserts that the game's SDK
structures have the kit's layouts, and `sl_port.py sdk` lists each SDK function the game calls that nothing defines.
The matrix functions compute in the console's order, with `fmaf` where its paired-single code fused, but take `sinf`,
`cosf` and `tanf` from the host and compute reciprocal estimates exactly, so some results differ in the last place.

## The GX front end

sonarlib's source tree holds a GX front end, `sonar/dev/gx_frontend.h`, which records native frames from GX command
streams. It is test scaffolding, never installed. A port does not link it even to boot: a file that calls GX becomes a
seam on a kit from the port's first build.

## 64-bit and endianness

GameCube code assumes 32-bit pointers, big-endian data loaded in place, and its compiler's type rules. sonarlib
handles what is the same in every game. The integers that hold addresses and the structures read from files are the
game's own, and the rewrite passes and the port's portability edits fix them. sonarlib is tested only on 64-bit Linux
with Vulkan; 32-bit hosts are build targets but untested, and a big-endian host fails at configure.

### Types and compiler rules

The game's units build against the host's C and C++ libraries. Where the console's library gives other results and
the game depends on them, as with MSL's math functions and `rand`, the port compiles the decompilation's own code for
them, and `sonar/legacy/libm.h` and `libc.h` rename those functions so the game reaches MSL's code while the rest of
the process keeps the host's. `sonar/legacy/compiler.h`, included before each game unit, gives CodeWarrior's
extensions and intrinsics, such as `__declspec(section)`, `__cntlzw` and `__fres`, the console's results.
`__MWERKS__` is not defined, so code that tests it takes its other branch. C units compile as `gnu17`, since decompiled
C predates C23's `f()` meaning `f(void)`.

| Problem | What sonarlib or the port does |
|---|---|
| The decompilations define `s32` and `u32` as `long`, 64 bits on Linux and macOS | The port includes `sonar/legacy/types.h`, the console's typedefs at fixed width, in place of the game's |
| Undefined behavior CodeWarrior did not exploit: signed overflow, a pointer moved by a negative unsigned index, punning through pointers, null checks after a dereference | The game's units compile with `-fno-strict-overflow -fno-strict-aliasing -fno-delete-null-pointer-checks`, and casts between pointers and narrower integers are errors |
| A class's `operator new` that returns null when its pool is full | C++ units compile with `-fcheck-new`, so nothing is constructed at null |
| `rand` runs to the host's `RAND_MAX`, so a table indexed by it is overrun | `libc.h` renames `rand` and `srand` to `sl_legacy_` names, which the port's compiled MSL `rand.c` defines, and sets `RAND_MAX` to 32767 |
| Copies between overlapping bytes, which the console made in a fixed order | `libc.h` makes `memcpy` the host's `memmove`, and renames `strcpy`, `strncpy`, `strcat` and `strncat` to `sl_legacy_` versions that copy forward as MSL's did |
| A copy past an array into the rest of its structure | `compiler.h` lowers `_FORTIFY_SOURCE` to 1, so the copy goes through |
| Unsequenced changes to one value, such as `a[i] = i++` | GCC's `-Wsequence-point` and Clang's `-Wunsequenced` find them, and a portability edit spells the console's order |
| Size assertions that fail once pointers widen, and host padding in structures the game compares or saves | The port leaves the assertions out and clears the padding |
| `ATTRIBUTE_ALIGN(4)` or another alignment below 16 on a global array of 16 bytes or more: Clang lowers the array's alignment, while a unit that sees only its `extern` stores to it as 16-aligned and faults | The port's shadowed `types.h` defines the macro as at least 16, or gives each such `extern` the definition's attribute |

### Data

| Problem | What the port does |
|---|---|
| Big-endian assets read in place | The importer converts them to the host's layout once ([Assets and the importer](#assets-and-the-importer)) |
| Structures in the console's layout, in files or saves | A schema describes the layout, and `sonar_add_schema` writes converters both ways ([Schema files](file-formats.md#schema-files)) |
| Big-endian data an interpreter walks, whose fields the importer cannot find | It stays in the console's bytes, read through `sl_load_be16` and its relatives in `sonar/endian.h` |
| Address integers, raw offsets and sizes, pools, floats converted past an integer's range | The passes below |
| A value's bytes read at another width than they were written | [Byte-order puns](#byte-order-puns) |
| Integer division by zero, and `INT32_MIN / -1`, which trap on x86 | `sl_int_divw`, `sl_int_divwu` and their remainders in `sonar/legacy/math.h` give the console's results |

The game's own byte swaps, written for a big-endian CPU, are fixed in an override of its helper by what each means. A
swap of little-endian data, such as a protocol's packets, becomes `sl_load_le32` or its relatives; a cipher's pass over
whole words reads and writes them with `sl_load_be32` and `sl_store_be32`; a swap the CPU never reads stays a swap,
through `sl_bswap32` and its relatives. Where the caller assembled the value from bytes itself, it is overridden too.

### The host64 pass

A matching decompilation keeps addresses in 32-bit integers, as the original did. On a 64-bit host, `host64` retypes
each integer that holds an address as `uaddr`, or `saddr` where it was signed. The port declares them as `uintptr_t`
and `intptr_t` in a header every unit reads, such as its shadow of the game's types header, and
`[rewrite.host64] unsigned` and `signed` rename them.

A slot (a variable, field, parameter, result, array element or pointee) holds an address when an address reaches it,
through assignments, calls, returns or a virtual function's overrides, and something uses it as one: a cast to a
pointer, a store into a pointer-wide integer, or a variadic argument read as an address, such as printf's `%p`. So an
id from a getter, or a pointer's low bits kept as a key, stays 32 bits. Each declaration of the slot is retyped, in
headers and definition alike. Where the value leaves the decompilation, as into an SDK function's parameter, it
narrows explicitly: `(u32)(uaddr)p`.

The pass reports and leaves sites in macro expansions, templates and files `[rewrite.host64] keep` names; union fields
and bit-fields; and addresses read out of bytes, such as `*(u32 *)(buf + 8)`, which the port fixes by the data's
layout. The report is `sl_port/rewrite/host64.txt` in the build directory. In a port's gate, this fails while a unit
still converts an address through a 32-bit integer:

```sh
python3 sonarlib/tools/port/sl_port.py rewrite --out build/sl_port --pass host64 --check build/compile_commands.json
```

### The layout pass

A decompilation reaches into records by the console's offsets where nobody has named the field, as in
`*(u32 *)((u8 *)this + 0x10)`, and allocates them by the console's sizes, as in `operator new(0x24)`. Once a record
holds a pointer, the host's offsets and sizes differ. `layout` lays out each record as CodeWarrior did and names what
the number meant:

- An offset at a field's start becomes `__builtin_offsetof`: `(u8 *)p + 0x20` becomes
  `(u8 *)p + (__builtin_offsetof(Actor, pos[2]))`.
- A whole number of a record's console size given to an allocator becomes `sizeof(T)` or `(n * sizeof(T))`. The
  allocators are `operator new`, `operator new[]`, `__construct_new_array`, `malloc`, `calloc`, `realloc` and those
  `[rewrite.layout] allocators` names.
- A scalar read at a record's start, `*(u16 *)entry |= 2`, where the host has a vtable pointer, becomes the first
  field's offset.
- A function a source file defines `inline` where its class declares it without loses the `inline`. Otherwise the host
  emits it, and with a key function the class's vtable, only where it is used, and other units fail to link.

CodeWarrior put the bases in order, each at its whole size and an empty one at none, and the vtable pointer in the
first base or where the class declares its first virtual function. Pointers and `long` are 4 bytes, `long double` 8,
an enum 4 and a pointer to a member function 12.

The pass reports and leaves an offset inside a scalar field, in padding, past the record's end or in a bit-field; one
a macro spells or a template holds; and a record with a virtual base. An offset inside a field usually means a
function on the wrong class, and one past the end a record declared short: both are the decompilation's to fix. The
report is `sl_port/rewrite/layout.txt`.

The pass also aligns each array or record of static storage of at least 32 bytes to 32, as the console's linker did,
since the game may hand such a buffer to a disc read's DMA and check it. `[rewrite.layout] aggregate_alignment`
changes the size, and 0 turns the rule off.

The rules below find faults as well as edits. `rewrite --pass layout --faults`, given the same arguments, fails on
each, and belongs in the port's gate; the build only prints their count. A fault
is fixed in the decompilation or by an override or, where a review finds the code right, named in one of the pass's
review lists as the report keys it, with the reason in a comment. An entry that names no fault is a fault too.

#### Counts of bytes

The console's code clears, copies and compares by counts of its own bytes: a table of 1,024 pointers by `0x1000`,
which on the host reaches half the table without failing anywhere. The pass judges each call of `memcpy`, `memmove`,
`memset`, `memcmp`, `bcopy`, `bzero`, their `__builtin_` forms, and the game's own such functions, which `byte_counts`
names with their arguments' roles:

```toml
[rewrite.layout]
# copy_bytes(dst, src, bytes) and clear_words(dst, value, bytes).
byte_counts = ["copy_bytes(p, p, n)", "clear_words(p, -, n)"]
```

A count over bytes of no type, over objects both sizes alike, or built on `sizeof` stays. A count over pointers, or
over records that hold one, must be of whole objects, and its terms are named: `memset(table, 0, 0x1000)` becomes
`memset(table, 0, (1024 * sizeof(void *)))`, and a run of a record's members becomes a difference of
`__builtin_offsetof`. Any other such count is a fault, as is any count in an override or the port's own text, whose
author spells it by `sizeof`. A count a review finds is of bytes alone, such as a heap's arena cleared by its size,
goes in `bytes`:

```toml
[rewrite.layout]
# The pool's whole arena, by the size the allocator gave: its nodes are laid in it by their addresses.
bytes = ["src/game/heap.cpp Heap::Heap memset: size"]
```

#### Pools

Some games carve records from fixed-size pools, and play depends on where a pool fills: an effect or an enemy the pool
refuses is not made. The host's larger records would fill it sooner. The port names the pools' allocators, with the
size argument's role `n` and any other's `-`:

```toml
[rewrite.layout]
pools = ["Heap::alloc(n)"]
```

A function that passes its own integer parameter to one as the size, such as a class's `operator new` over the pool,
is one too. Before each allocation from one of them of a record the host sizes otherwise, the pass says the console's
size: `new Enemy(3)` becomes `(sl_mem_console_size_next(sizeof(Enemy), 0x2c), new Enemy(3))`. The allocator, the
port's override, reads it with `sl_mem_console_size`, counts it in the pool, and holds the larger record in a scaled
slot ([Arenas and heaps](threads-and-memory.md#arenas-and-heaps)). The report lists the allocations the pass cannot
say, such as one in the port's own text, whose author calls `sl_mem_console_size_next` itself.

#### Objects read as another type

The pass lists each cast of a variable's address to a pointer to a larger type, such as `(Date *)&local`: the game
reached past a global into the next, where the console's linker had placed it, and on the host that is out of bounds.
A port fixes it with an override, or names it in `in_bounds` where the code stays within the variable.

It also follows each object of static storage, and each object passed by a byte or `void *` pointer, through casts and
calls across units, and compares the types the code reads it as at the bytes it reads, since fields that met on the
console part on the host. A variable read only as one other type of its size is declared as that type; a step by a
record's console size, `rows += 8`, becomes `rows += sizeof(Row)`; and a read through a pointer member typed as the
wrong record becomes the right one's member when `data` names it. Any other finding is fixed by an override or named
in `punned`.

```toml
[rewrite.layout]
# Menu::reset clears the first word alone, the label's.
in_bounds = ["src/game/menu.cpp Menu::open label"]
# The scene's model is a Ginja model whose center no code reads through the chunk's view.
punned = ["src/game/scene.cpp Scene::bounds SceneModel.center through model"]
# The chunk model member holds a scene model.
data = ["src/game/rock.cpp Rock::Rock ChunkModel.r through chunk_model as SceneModel"]
```

### The convert pass

C and C++ leave a float converted past an integer's range undefined. To an unsigned 32-bit integer, CodeWarrior called
its runtime's `__cvt_fp2unsigned`, which gives 0 below 0 and `0xFFFFFFFF` from 2³² up and for a NaN; x86-64 gives
`0xFFFFFFFF` for -1.5 and wraps from 2³² up. To a signed integer of 32 bits or fewer, or an unsigned one of 8 or 16
bits, it used `fctiwz`, which saturates at the signed 32-bit range and keeps the low bits, so `(s16)3e9f` is -1 on the
console and 0 on x86-64.

`convert` wraps each such conversion, implicit or by a cast: `u32 n = f;` becomes `u32 n = __cvt_fp2unsigned(f);`,
and `s16 n = f;` becomes `s16 n = sl_fp_fctiwz_i32(f);`. Conversions to `bool` or to a 64-bit integer, and constants,
are left. The report is `sl_port/rewrite/convert.txt`.

The pass checks itself against the console's code: in each function, the conversions of each kind must be as many as
the console's function holds in the decompilation's split object of the unit, counting its calls to
`__cvt_fp2unsigned` and its `fctiwz` instructions. A count that differs is a conversion the walk missed, or one
CodeWarrior's optimizer repeated, merged or dropped. Where a review finds the values right, the port names the
function in `reviewed`, or `fctiwz_reviewed`, with the console's count:

```toml
[rewrite.convert]
# clip converts its argument at its compare and at its return: twice, from one value.
reviewed = ["src/audio/emitter.c set_parameters 2"]
# The loop of two at line 40 is unrolled: its one conversion is made twice.
fctiwz_reviewed = ["src/math/reduce.c reduce 2"]
```

`sl_port.py rewrite --pass convert --faults` fails on a count that differs and no entry names, on a console function no
definition matches, and on an entry that no longer applies. A port's gate runs it.

### Declarations that disagree

A decompilation declares a function or a variable in each unit that uses it, often as the caller's decompiler wrote
it, and one unit's declaration can disagree with the definition in another: a parameter missing, a narrow return read
as a word, a struct by value read as its address. On the console that often changed nothing; on a 64-bit
little-endian host it can change a value. Only a link sees every unit's declarations, so `sonar_port_declarations` adds
a GCC LTO link and a test that fails on any disagreement a review has not read:

```cmake
sonar_port_declarations(NAME mg_declarations TARGETS mygame_game
                        REVIEWED "${CMAKE_CURRENT_SOURCE_DIR}/tests/declarations.toml")
```

With GCC 15 or later, the targets' units carry LTO bytecode beside their code, and `mg_declarations_link` joins it with
`-Wlto-type-mismatch` and `-Wodr`, making no program; the programs still link without LTO. With another compiler the
test is skipped. Each warning is keyed by its kind, the name it quotes and its files:

```toml
[[reviewed]]
warning = "lto-type-mismatch"
name = "is_ready"
files = ["decomp/src/main/ready.c", "decomp/src/ui/menu.cpp"]
reason = "menu.cpp reads an s32 where the definition returns u8: the upper bits are undefined on the host."
fixed_by = ["override/menu_open.cpp"]
```

`reason` is required, and each file `fixed_by` names must exist. `count` covers several warnings with one key, as for
a template's specializations. The test fails on a warning no entry names, printing the entry it would take, and on an
entry no warning matches.

### Byte-order puns

A value's bytes written at one width and read at another differ between the console's big-endian CPU and a
little-endian host: `((u8 *)&color)[3]` is an RGBA word's alpha on the console and its red on the host. The importer
converts the assets, but code that reads a value's bytes stays as the decompilation spells it. `sonar_port_puns` adds a
test that lists each such place and fails on any a review has not read:

```cmake
sonar_port_puns(NAME mg_puns SAFE "${CMAKE_CURRENT_SOURCE_DIR}/tests/puns.toml")
```

The test runs `sl_port.py puns` over the build's units, with the overrides in place, and over the port's own, since a
seam reads the game's structures too. It is skipped without libclang. Two types' bytes line up when each scalar of one
meets a scalar of the same size at its offset, or none: an `int` and a `float` do, a `u32` and the `u8` at its offset
do not. A finding is one of four patterns: a `cast` of a pointer between types whose bytes do not line up; an `index`,
such a cast to a character pointer subscripted or dereferenced; a `copy` between them by `memcpy`, `memmove` or a
helper `[puns] copies` names; and a `union` member used over another of another width. A byte or `void *` parameter
is followed into its function, up to 8 calls deep, so a helper that reads byte 3 of what it is given is found at each
call that passes it a word.

```toml
[puns]
copies = ["copy4"]            # the game's copy helpers: the destination first, the source second
host_order = ["ColorBytes"]   # the unions and structures the port declares in the host's order
units = ["seam", "adapter", "importer"]  # the port's directories whose units are walked too: the default

[puns.macros]                 # the macros the port has made the host's, each with its reason
__HI = "fdlibm.h picks the high word by __LITTLE_ENDIAN, which sonar/legacy/libm.h defines on such a host"
```

Each finding is keyed by its function, its pattern, its types and its ordinal among such findings in the function;
the report, `sl_port/rewrite/puns.txt`, gives its file and line. The safe list names each finding a review read as
safe:

```toml
[[safe]]
function = "Fade::render()"
pattern = "index"
types = "u8 from u32"
ordinal = [1, 2]
reason = "Both bytes are 0xFF or both 0: the word reads the same in either order."
```

The test fails on a finding no entry names and on an entry no finding matches. A pun that changes a value is fixed by
a portability override that builds the console's value arithmetically: `(u8)(word >> 24)` for its byte 0, and
`a << 24 | r << 16 | g << 8 | b` for a word of its bytes. The check cannot see a value that reaches another type
through a stored pointer, a template's dependent types, or a pun only a run shows.

## Inline assembly and paired singles

GameCube code uses PowerPC inline assembly and paired-single math, mostly in matrix libraries, fast copies and
decoders. Code that keeps a C branch for other compilers takes it, since `__MWERKS__` is not defined; each other block
needs a C equivalent in an override. `sonar/legacy/math.h` has the paired-single registers and instructions in C, one
function per instruction with the assembly's operand order and the console's arithmetic, so a fallback reads line for
line against the assembly it replaces:

```c
#include <sonar/legacy/math.h>

/* psq_l f0,0(r3),0,0 / psq_l f1,0(r4),0,0 / ps_add f2,f0,f1 / psq_st f2,0(r5),0,0 */
static void add_pair(const float* r3, const float* r4, float* r5) {
    const sl_ps f0 = sl_ps_load(SL_PS_EA(r3, 0));
    const sl_ps f1 = sl_ps_load(SL_PS_EA(r4, 0));
    const sl_ps f2 = sl_ps_add(f0, f1);
    sl_ps_store(SL_PS_EA(r5, 0), f2);
}
```

`sl_ps_psq_l` and `sl_ps_psq_st` decode a GQR's quantization as the hardware does. `sonar/legacy/fp.h` has the scalar
instructions, among them `sl_fp_fctiwz`, and the single-precision arithmetic.

## Floating-point determinism

Gameplay that must match the original to the bit, as replays and physics-driven events do, needs the console's
floating-point results. Correctly rounded operations agree on both; these are the places that differ:

| Source | On the console | In a port |
|---|---|---|
| Fused multiply-add | CodeWarrior fused `a * b + c` in units built with contraction on | Contraction is off, and `__fmadds` and its kin are rounded once through `sl_fp_madds` and its kin. Where the original fused elsewhere and the result matters, a portability edit calls `sl_fp_madds`; `p_UNIT_name_FP_CONTRACT` says which units fused. |
| Reciprocal estimates | `fres` and `frsqrte` give the hardware's table estimates | `__fres` and `__frsqrte` give the hardware's bits |
| Float to integer | `fctiwz` and `__cvt_fp2unsigned` saturate | [The convert pass](#the-convert-pass) |
| Single-precision multiply | A factor that holds an unrounded double is first rounded to 25 bits | `sl_fp_muls` and its relatives do the same |
| Math library | The game links MSL | `sonar/legacy/libm.h` sends the game to MSL's code, which the port compiles with `SONAR_LEGACY_LIBM_UNIT` defined. `sl_port.py libm` fails on any call into the host's math library but `fma` and `fmaf`. |
| Denormals | A game may set the FPSCR's non-IEEE bit, which flushes them to zero | Not reproduced |

The Dolphin SDK kit's matrix library is the exception to the math rule ([The Dolphin SDK kit](#the-dolphin-sdk-kit)).

## CodeWarrior's runtime and static initializers

CodeWarrior's compiler called helpers from its runtime by name, and a decompilation calls them by hand.
`sonar::legacy` links `sonar_legacy_runtime`, which defines them for the host with C linkage under the names the game
already declares; `sonar/legacy/runtime.h` declares them for seams. They stay static in every build.

| Name | On the host |
|---|---|
| `__construct_array`, `__destroy_arr` | Construct the elements first to last, and destroy them last to first |
| `__construct_new_array`, `__destroy_new_array` | The same, after the console's 16-byte header, freed with the global `operator delete[]` |
| `__register_global_object` | Adds an object to a destructor chain that runs only when the port calls `sl_legacy_run_global_destructors()`, since a GameCube game's `main` never returns |
| `__cvt_fp2unsigned` | The console's conversion of a double to an unsigned 32-bit integer; a unit must declare it on a double |
| `__copy` | Copies bytes forward, one at a time |

A unit registers a static initializer as CodeWarrior did, with a pointer in the `.ctors` section:

```c
__declspec(section ".ctors") static void *const __sinit_TItem_cpp_ref = (void *)__sinit_TItem_cpp;
```

The overlay rewrites each such declaration, removing the `__declspec` and writing `SL_CW_CTOR(name)` after the
semicolon on the same line, so no line moves. The host then runs these before `main`, in link order, and in each unit
before the initializers its own compiler emits, as the console's `.ctors` table ran. A `.ctors` declaration of another
form, or any `.dtors` entry, fails the configure with its file and line.

`sl_port.py census` lists as `uninitialized` each unit the console's `.ctors` table ran and the host does not
initialize, which includes one whose initializer the host's compiler folded into data; the port checks that data
against the console's.

## Assets and the importer

A port ships no game data. The player brings their own disc, and the port's importer, a host program, converts its
files into a package once; the game then reads the package. `sl-disc` checks and extracts a disc image, and `verify`
exits 1 when the image does not match:

```sh
sl-disc info game.iso
sl-disc verify game.iso --id GXXE01 --revision 0 --sha1 sys/main.dol=DIGEST
sl-disc extract game.iso disc
```

The importer links `sonar::import` (`sonar/import.h`). It begins an import with the disc, the package to write, a cache
directory and its own id and version, then adds one entry per file of the package: its path, the disc ranges it reads,
a named and versioned recipe, and a convert function that writes its bytes.

```c
#include <sonar/import.h>

static sl_result copy_file(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    (void)user;
    return sl_import_write(out, inputs[0], sizes[0]);
}

static int import_game(const char* disc, const char* package) {
    sl_import_desc desc = {0};
    desc.source = disc;
    desc.output = package;
    desc.cache = "import-cache";
    desc.importer = "mygame";
    desc.importer_version = 1;
    sl_import* imp = NULL;
    if (sl_import_begin(&desc, &imp) != SL_OK)
        return 1;

    const sl_import_input input = {"Stage/forest.arc", 0, 0}; /* the whole file, any case */
    sl_import_entry entry = {0};
    entry.path = "stage/forest.arc";
    entry.inputs = &input;
    entry.input_count = 1;
    entry.recipe = "copy";
    entry.recipe_version = 1;
    entry.convert = copy_file;
    (void)sl_import_add(imp, &entry); /* finish returns the first failure */
    return sl_import_finish(imp, NULL) == SL_OK ? 0 : 1;
}
```

Each entry's key covers the importer, the recipe and the input bytes, so a later run converts only what changed, and
the same inputs give the same bytes. A file the game reads as it is, such as a movie, is added with
`sl_import_add_copy`. `sl_import_verify` checks the SHA-1s of the files the importer expects.

A disc file the importer leaves out is recorded with `sl_import_leave` and a reason, so a missing file is a clear stop
instead of a crash elsewhere: the game stops with the path and the reason when it asks for a file left as
`SL_IMPORT_LEFT_PENDING`, while `SL_IMPORT_LEFT_UNUSED` and `SL_IMPORT_LEFT_DEFERRED` refuse it with a log line and let
the game go on.

A file whose structures point to one another, such as a model or a motion, is converted with `sl_schema_walk`
(`sonar/import_walk.h`), given the file's bytes, the slots its relocation table lists and the root's type. The schema's
[pointer targets](file-formats.md#pointer-targets) lead the walk to every structure, array and string, each copied at
its host size and alignment. The walk fails on a slot no pointer reached, a pointer no slot lists, or bytes no object
covers that are not padding.

The glue mounts the package with `SL_MOUNT_PACKAGE`, naming the importer it must come from:

```c
sl_mount_desc mount_desc = {SL_SIZE(sl_mount_desc)};
mount_desc.name = "game";
mount_desc.host_path = package_path;
mount_desc.flags = SL_MOUNT_PACKAGE;
mount_desc.importer = "mygame";
mount_desc.importer_version = 1;
sl_mount mount;
const sl_result mounted = sl_fs_mount(&mount_desc, &mount);
```

A package from another importer or version, or one written for other pointer and `long` sizes or byte order, fails
with `SL_ERROR_VERSION_MISMATCH`, so the player imports again. The SDK kit's DVD library serves the mount as the disc.
`sl-package` lists, verifies and extracts a package ([File formats](file-formats.md)).

## Modules and the host allocator

A port links the game's relocatable modules (RELs) into its executable and runs each module's set-up where the
original loaded it; the SDK kit's `OSLink` links nothing and returns `FALSE`. A port that replaces the global
`operator new` with its game's sends what a thread asks for inside a host scope to the host's allocator, since a GPU
driver's shader compiler and other C++ libraries in the process reach it too
([The allocator](threads-and-memory.md#the-allocator)).

## The seam audit

`sl-seam-audit` checks that every file of the port that names a console API is accounted for. It scans each unit in the
port's `compile_commands.json` under the root, and each file it includes in quotes, against the port's policy:

```sh
sl-seam-audit --policy seam-policy.toml --commands build/compile_commands.json --root .
```

```ini
[category.GX]
names = "GX"
headers = "dolphin/gx.h dolphin/gx/"

[file.title_screen]
path = "decomp/src/game/title.c"
category = "GX"
kind = "transitional"
note = "draws the logo through GX until its seam is written"
```

A category gives its name prefixes and its headers; a name is a prefix followed by an upper-case letter or a digit.
Each file entry gives a path from the root (a folder when it ends in `/`), its category, its kind and a note. The
kinds are `transitional` (still calls the API until its seam is written), `list` (builds display lists a kit decodes),
`reference` (built only into a test's reference program), `types` (names the API's types or headers and calls
nothing), `unsupported` (built but never run), `sdk` (one of the SDK's own units) and `glue` (the port's). The audit
exits 1 on an unlisted file, a call in a `types` file or a stale entry, and 2 on bad arguments or an unreadable input.
A name followed by `(` is a call unless it follows a name that does not start an expression: `return GXEnd()` calls,
`void GXEnd(void);` declares, and a macro's name in its `#define` is not a call.

The audit reads the port's sources. `sl_port.py symbols --none <regex> <file>...` reads what the build made: it fails
when an object, a library or the program defines or uses a symbol the pattern finds, by the toolchain's `nm`
(`--nm`). A port that reaches an API only through seams runs it on everything it links, such as
`symbols --none '^GX[A-Z]'` for GX, so a stub or an SDK header's inline code linked back in fails the build's tests.

## Goldens, measured runs and profile-guided builds

A port tests itself with sonarlib's development API, outside the version promise: golden images of its frames,
measured runs, state dumps and replays, which [Testing a port](testing.md) describes. A port's release can be a
profile-guided build trained on runs the port adds ([Profile-guided builds](building.md#profile-guided-builds)).
