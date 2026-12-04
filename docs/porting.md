# Porting a game

This page is for the person writing a port: someone who knows a decompiled GameCube game's code, GX, the Dolphin SDK
and the middleware the game uses, and wants to build that code natively on sonarlib. It covers how a port is laid out
and built, where the game's code meets the library, how the code and its data move to a 64-bit little-endian host,
and how a port checks its seams. Read [Getting started](getting-started.md) first.

## Where a port lives

A port is a repository of its own. The decompilation is a git submodule in it, pinned to one commit, and the port
never edits its files: the decompilation's own build, the matching one, stays as it is. sonarlib's source tree sits
beside it, as a git submodule or a checkout, and the port's build adds it with `add_subdirectory`. The porting helpers
(`sl_port.py`, the CMake functions below and the `sonar/dev/` API) are in the source tree and not in the installed
package, so a port builds sonarlib from source.

| Path | What it holds |
|---|---|
| `decomp/` | The decompilation, at its pin |
| `sonarlib/` | sonarlib's source tree |
| `port.toml` | The manifest: where the decompilation is and how to configure it, the units the port replaces or leaves out, and the gate |
| `port.lock` | The pin and each edit's base, which `sl_port.py` writes |
| `CMakeLists.txt` | The native build |
| `seam/` | The port's files for the units it replaces whole |
| `override/` | The functions the port overrides, one a file |
| `include/` | The headers the port shadows, each at its include path |
| `adapter/` | The platform glue: start-up, the loop, files and saves |
| `importer/` | The asset importer, a host program |
| `tests/` | The port's goldens, replays and other tests |
| `seam-policy.toml` | The seam audit's policy |

`sl_port.py` reads `port.toml`, `port.lock`, `override/` and `include/`, and finds the decompilation where `port.toml`
says. The other names are a convention.

### Edits

Every change to the game's code takes one of three sizes:

- **A replaced unit.** `[units] replace` in `port.toml` names it, and the port compiles a file of its own in its
  place, by convention in `seam/`. This suits a unit that is mostly seam.
- **An overridden function.** A file in `override/`, `.c` or `.cpp`, holds one function's whole definition after a
  tag line. The build compiles it inside the original's unit, where the original definition was, through an overlay
  of the unit's source, so it sees the unit's includes, statics and macros. The tag's address finds the original
  again however upstream renames, splits or merges its file.
- **A shadowed header.** A whole copy of a header under `include/`, at its include path, compiled in place of the
  decompilation's, after a tag line. The path is under an include root, or under a stand-in folder (`decomp.stand_ins`)
  for the console's C library header that the host's at that path stands in for, when a unit needs a name only the
  console's has: `include/stdlib.h` shadows a decompilation's `include/clib/stdlib.h`, holding the host's header by
  `#include_next <stdlib.h>` and declaring the console library's extra names. A header newly shadowed, or no longer,
  compiles every unit of the port again: the port's include directories end with an empty folder named by the set of
  shadowed headers, so each compile command changes with the set.

A **rewrite pass** changes the code by a rule instead, as the port builds: its edits are written into the build
directory, never into the port's tree, and the port chooses at configure time whether to run it. Where a pass edits an
override, as `convert` does, it edits a copy of the file in the build directory, which the unit then compiles in the
override's place; the file in `override/` stays as its author wrote it. `host64` types the
game's address integers for a 64-bit host ([The host64 pass](#the-host64-pass)), `layout` names the fields and
records the game reads at the console's raw offsets and sizes ([The layout pass](#the-layout-pass)), and `convert`
converts the game's floats to integers as the console did ([The convert pass](#the-convert-pass)).

```c
// sonar-override: main 0x80012345 portability
// sonar-shadow: portability
```

An override's tag gives the module (the DOL or a REL, by its name in the decompilation's config), the function's
address (`0x80012345`, or with its section, `.text:0x80012345`) and the edit's kind. `name` and a qualified name after
the kind find a local function that the source names otherwise than its symbol. A shadowed header's tag gives the kind
alone. An edit that keeps the match belongs upstream in the decompilation instead, so the port has nothing to carry.

Each edit is of one of five kinds, which `sl_port.py status` counts:

| Kind | For |
|---|---|
| `seam` | A call site of the console's API that moves onto sonarlib, such as a GX state block that becomes a material made once |
| `portability` | 64-bit and byte-order fixes, a C fallback for inline assembly, the console's integer and float results |
| `interpolation` | An owner hook at the game's draw dispatcher, or a snap at a cut or warp ([What a port supplies](time-and-frames.md#what-a-port-supplies)) |
| `enhancement` | Something the port adds for the host, with a setting that turns it off |
| `change` | New or changed game behavior, on or off as the port chooses |

### The manifest

`port.toml` is written by hand. Unknown keys are errors.

```ini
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

[rewrite.host64]
unsigned = "uaddr"
signed = "saddr"

[rewrite.layout]
allocators = ["game_alloc"]

[gate]
command = ["python3", "gate.py"]
```

| Key | Meaning |
|---|---|
| `port.name`, `port.prefix` | The port's name, and the prefix of the CMake variables `sonar_port_read` sets. Required. |
| `decomp.path`, `decomp.config` | The decompilation's folder, and its decomp-toolkit config from there. Required. |
| `decomp.configure` | The decompilation's configure command, or a list of commands, which writes its `objdiff.json`. Required. A command that starts with `python3` or `python` runs with the Python that runs `sl_port.py`, on every host. |
| `decomp.remote`, `decomp.branch` | Where `sl_port.py update` fetches from: `origin` by default, or `.` to follow a branch of the decompilation itself. |
| `decomp.include` | The decompilation's include roots. |
| `decomp.resolve_flags` | Extra compiler flags for reading the decompilation's sources when an edit is located. |
| `decomp.stand_ins` | The decompilation's own stand-ins for the host's headers, such as its `stdio.h`, which no unit the port compiles may reach. |
| `units.replace`, `units.leave_out` | The units the port replaces with its own files, and those it does not build, by pattern. |
| `rewrite.host64.unsigned`, `rewrite.host64.signed` | The names of the address types the `host64` pass spells, `uaddr` and `saddr` by default. The port declares them. |
| `rewrite.host64.keep` | The decompilation's files, by pattern from its root, that `host64` reports and does not edit. |
| `rewrite.layout.allocators` | The game's own allocators, beside C++'s and CodeWarrior's, whose size the `layout` pass names by `sizeof` ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.aggregate_alignment` | The size and alignment of the `layout` pass's alignment rule, 32 by default, a power of two; 0 turns the rule off ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.in_bounds` | The casts of a variable's address to a larger type that a review found stay in the variable's bytes, each `<file> <function> <variable>`, which `rewrite --faults` passes ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.punned` | The reads of an object as a type the host lays out otherwise that a review found safe, each `<file> <function> <what>` as the report keys it, which `rewrite --faults` passes ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.data` | The reads through a pointer member of an object of another type than the member's, each `<file> <function> <what> as <type>`, the report's key and the type the object is, which the `layout` pass spells as that type's member at the bytes the console read ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.byte_counts` | The game's own functions that take a count of bytes, beside the C library's, each `<function>(<p, n or - for each argument>)`: `p` a pointer to the bytes counted, `n` the count, `-` any other, as `copy_bytes(p, p, n)`. The `layout` pass names the counts their callers give them by `sizeof` ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.bytes` | The counts of bytes over objects the host sizes otherwise that a review found count the console's bytes and no objects, each `<file> <function> <call>: <count>` as the report keys it, which `rewrite --faults` passes ([The layout pass](#the-layout-pass)). |
| `rewrite.layout.pools` | The allocators of the game's pools, which count the console's bytes, each `<function>(<n or - for each argument>)`, `n` the size, as `Heap::alloc(n)`. The `layout` pass says the console's size of each record allocated from one, which the allocator reads ([Pools](#pools)). |
| `rewrite.convert.function` | The name of the console's conversion of a float to an unsigned 32-bit integer, `__cvt_fp2unsigned` by default, which the `convert` pass calls ([The convert pass](#the-convert-pass)). |
| `rewrite.convert.include` | The header each file with a wrapped conversion to unsigned includes for it, `sonar/legacy/runtime.h` by default. |
| `rewrite.convert.reviewed` | The functions a review found the console converts to unsigned another way than the conversions the pass found, each `<file> <function> <the console's calls>`, which `rewrite --faults` passes ([The convert pass](#the-convert-pass)). |
| `rewrite.convert.fctiwz_function` | The function that gives the integer the console's `fctiwz` gave, `sl_fp_fctiwz_i32` by default, which the `convert` pass calls for each conversion to a signed or narrow integer; empty leaves those as they are. |
| `rewrite.convert.fctiwz_include` | The header each file with such a wrapped conversion includes for it, `sonar/legacy/fp.h` by default. |
| `rewrite.convert.fctiwz_reviewed` | The functions a review found the console converts by `fctiwz` another way, each `<file> <function> <the console's fctiwz>`, which `rewrite --faults` passes. |
| `puns.copies`, `puns.host_order`, `puns.units`, `puns.macros` | The game's copy helpers, by name, destination first, which `sl_port.py puns` reads as copies; the unions and structures the port declares in the host's order, by name, whose members' reads are no `union` finding; the port's directories whose own units it walks too (`seam`, `adapter` and `importer` by default); and the macros the port has made the host's, a table of each one's name and reason, whose text is no finding ([Byte-order puns](#byte-order-puns)). |
| `gate.command` | The command that must pass before `update` keeps a new pin, run as `decomp.configure`'s are. |
| `sdk.units`, `sdk.later` | The SDK's units by pattern, for `sl_port.py sdk`, and those whose functions the check leaves out, such as GX's. |

An entry of `replace`, `leave_out` or `stand_ins` that starts with `!` takes back what an earlier entry took, as in a
`.gitignore`: the last entry that takes a unit decides. Every pattern must take something.

### sl_port.py

`sl_port.py` is in sonarlib's `tools/port/`. It needs Python 3.11, git and clang's Python bindings. Each command takes
`--port` and the port's root, the current directory by default:

```sh
python3 sonarlib/tools/port/sl_port.py --port . status
```

| Command | What it does |
|---|---|
| `configure --out dir [--rewrite pass]...` | Runs the decompilation's configure where needed and `check`, then writes the overlays and `sl_port.cmake`. With passes, it checks that libclang loads and leaves the overlays to `rewrite`. The build runs it. |
| `rewrite --out dir --pass pass... [--jobs n] [--check \| --faults] compile_commands.json` | Writes every unit's file in `dir/tree/`, with the overrides, the shadows and the passes' edits, a copy of each override a pass edits in `dir/tree/.port/`, and each pass's report in `dir/rewrite/pass.txt`. A unit is parsed again only when its command or a file its parse read changes. `--check` parses the units as they compile, writes nothing, and fails where a pass would still edit or a diagnostic it removes is left. `--faults` parses them as the build does, writes no unit's file and no report, and fails where a pass lists a fault, as `layout` lists a read past a variable. The build runs it without either. |
| `check` | Proves the decompilation is at the pin and unmodified, and each edit's base is the lock's. |
| `lock [--repin]` | Locates each edit at the decompilation's HEAD and writes `port.lock`. |
| `update [commit] [--dry-run] [--resolved dir]` | Moves the pin, upstream's branch by default, merging upstream's changes into each edit three ways, and keeps the new pin only when the gate passes. An override whose merged definition reads as its new original, its note before the definition aside, is retired: deleted and reported, as is a shadow that reads as its new original, but a stand-in's, without which the host's header is included. A shadow follows its header where upstream moved it, and `port.toml` follows upstream's renames: a unit gone whose source upstream moved to a new unit's, as git's rename detection finds it or by the file's name where one gone and one new unit alone share it, or kept as one renamed, takes the new unit's name in `units.replace`, `units.leave_out` and the other tables that name the decompilation's units and files, and a moved file its new path; `port.toml` names the pin's units until then, as its check there needs. Conflicts go to `.sl_port/update`, which `--resolved` then names; a failed gate puts the resolved merges back there. Without a commit it refuses to move the pin back, when the branch is behind it. |
| `new module address kind [file]` | Starts an override: its tag and the original's definition. |
| `shadow path kind` | Starts a shadowed header: its tag and the original's text, from the first include root, else stand-in folder, that has the path. |
| `show module address` | Prints a function's symbol, unit, source and definition. |
| `status` | Prints the units' readiness, the units with no source, and the edits by kind. |
| `headers --out dir compile_commands.json` | Preprocesses each unit the port compiles, and fails on any that reaches a stand-in. |
| `libm [--nm nm] object...` | Fails when an object calls the host's math library, but for `fma` and `fmaf`. |
| `sdk [--nm nm] library...` | Lists each SDK function the game calls that no library or object given defines, but `[sdk] later`'s. |
| `declarations --reviewed file --out dir sarif` | Fails on each warning of GCC's LTO link of the game, `-Wlto-type-mismatch`'s and `-Wodr`'s, that the reviewed list does not name, and on each entry no warning matches ([Declarations that disagree](#declarations-that-disagree)). `sonar_port_declarations`'s test runs it. |
| `puns --safe file --out dir [--jobs n] [--skip-missing test] compile_commands.json` | Lists each byte-order pun in the code the build compiles, in `dir/rewrite/puns.txt`, and fails on each the safe list does not name and on each entry no pun matches ([Byte-order puns](#byte-order-puns)). It never edits. `sonar_port_puns`'s test runs it. |
| `census [--target t] [--nm nm] [--json file] build_dir` | Builds the game's library, `name_game` by default, past failures, and lists the units that fail, each name nothing defines, and the units whose static initializers differ from the console's. Linux, GCC or Clang. |

Each command exits 1 with a message at its first failure; `census` exits 0 whatever fails.

### The build

A port's `CMakeLists.txt` adds sonarlib, reads the port with `sonar_port_read`, and compiles the decompilation's units
with `sonar_decomp_add_units`:

```cmake
cmake_minimum_required(VERSION 3.25)
project(mygame_port LANGUAGES C CXX)

add_subdirectory(sonarlib)
sonar_port_read(PREFIX MG PORT "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(mygame_game STATIC seam/boot.cpp)
sonar_decomp_add_units(mygame_game PREFIX MG ROOT "${MG_DECOMP_ROOT}" UNITS ${MG_PORT_UNITS} DROP_DEFINES MUST_MATCH)
target_include_directories(mygame_game PRIVATE ${MG_PORT_INCLUDE_DIRS})
target_link_libraries(mygame_game PRIVATE sonar::legacy sonar::kit_dolphin_sdk sonar::sonar)

add_executable(mygame adapter/main.c)
target_link_libraries(mygame PRIVATE mygame_game sonar::sonar)
```

A port that needs CMake 3.28 or later, as one that fetches sonarlib with FetchContent's `EXCLUDE_FROM_ALL` does, sets
`CMAKE_CXX_SCAN_FOR_MODULES` off before its targets. From 3.28 CMake scans each C++20 file for modules, which no port
has, and Ninja 1.13.2 has stopped such a build on an assertion over the scans' dependency files.
`sonar_decomp_add_units` turns the scan off for the decompilation's units; the variable covers the port's own files.

`sonar_port_read(PREFIX p PORT root [REWRITE pass...])` runs `sl_port.py configure` into the build directory and
sets, among others, `p_DECOMP_ROOT`, `p_PORT_UNITS` (the units the port compiles from the decompilation),
`p_PORT_REPLACED`, `p_PORT_LEFT_OUT`, `p_PORT_MISSING` (units with no source that the port neither replaces nor leaves
out) and `p_PORT_INCLUDE_DIRS` (the port's `include/` first, then the decompilation's roots, then the empty folder
named by the set of shadowed headers). CMake configures again when the decompilation's HEAD moves or a file is added
to `override/` or `include/`.

With `REWRITE`, every unit the port compiles compiles from its file in the build directory's overlay tree, which the
target `p_rewrite` writes before any unit compiles, by running `sl_port.py rewrite` with those passes. The step reads
`compile_commands.json`, so `sonar_port_read` turns `CMAKE_EXPORT_COMPILE_COMMANDS` on for the targets made after it.
A build after an edit compiles only the units the edit reaches. The passes need libclang's Python bindings, and
configure fails at once, saying what is missing, when they cannot be loaded.

The passes and the checks take a file as the decompilation's, the port's or neither's by the nearest folder that
holds it. Two kinds of folder are neither's wherever they lie, also under the port's root. sonarlib's own tree, which
`sl_port.py` knows by its place in it: a port's build may fetch sonarlib into its build directory, and no pass edits
or faults the library's headers there. And the build's directories, those `compile_commands.json`'s commands run in,
with what the build fetched and generated in them; the overlay tree keeps its place though it lies in one. A build in
the port's source folder itself has no directory apart from the port's folders: there sonarlib's files are still told
apart, and what else the build fetched or generated under the root counts as the port's text.

`sonar_decomp_add_units(target PREFIX p ROOT dir UNITS ... [DROP_DEFINES ...])` adds the units' sources, each with the
original build's plain `char` signedness and macros, and an overridden unit's overlay in place of its source. C units
compile as `gnu17` on GCC and Clang: decompiled C is older than C23, which made `f()` mean `f(void)`. With rewrite
passes, the target depends on `p_rewrite`. `DROP_DEFINES` leaves out macros that select the matching build. A unit
without a source, or in assembly, is an error: the port leaves it out or replaces it.

| Target | Who links it |
|---|---|
| `sonar::legacy` | The target that holds the game's units, so they compile with the console compiler's spellings and the exact flags ([Types and compiler rules](#types-and-compiler-rules)). GCC and Clang only. |
| `sonar::kit_dolphin_sdk` | The game's target: it defines the SDK's functions ([The Dolphin SDK kit](#the-dolphin-sdk-kit)). |
| `sonar::kit_musyx` | The game's target, when the game links MusyX: it defines MusyX's hardware layer ([MusyX](kits-and-formats.md#musyx)). |
| `sonar::sonar`, or the modules one by one | The seam files and the glue. |
| `sonar::import` | The importer ([Assets and the importer](#assets-and-the-importer)). |

[The targets](building.md#the-targets) lists every target.

## The three seams

The game's code meets sonarlib at three kinds of seam: kits, game seam files and the port's platform glue. Only the
port's own files call sonarlib: its seam files, its overrides and its glue. The decompilation's files, compiled as
they are, call no kit and no `sl_` function, and their calls to the SDK stay as the decompilation has them.

sonarlib is not a GX translation, emulation or interpretation layer. A port replaces the game's rendering at seams,
and both kinds of rendering seam call the render module, `sonar/render.h`, directly or through a kit
([Seams, kits and the renderer](rendering.md#seams-kits-and-the-renderer)).

### Kits

Most of a game's console API use sits inside middleware the decompilation holds as source. A kit replaces that
middleware's hardware-facing functions and leaves its logic alone. The port's seam file substitutes the middleware's
file, keeps its members and arithmetic, and hands the kit the values GX was handed.

| Kit | What it replaces |
|---|---|
| `sonar::kit_emu64` | A game's emu64, the N64-style display list layer: the port's glue calls the kit from emu64's entry points. |
| `sonar::kit_jsys` | JSystem's J2D quads and lines (`J2DGrafContext`, `J2DOrthoGraph`), `JUTResFont`'s glyphs and `JFWDisplay`'s clear. |
| `sonar::kit_jaudio` | JAudio's DSP microcode, rendered on the host, and its banks, wave sets and audio ROM, laid out for the host at import. |
| `sonar::kit_musyx` | MusyX's hardware layer, `hardware.c`, `hw_dspctrl.c`, `hw_aramdma.c`, `hw_dolphin.c`, `hw_volconv.c` and `dsp_import.c`, which the port leaves out of its build: the kit defines their functions under MusyX's names. |
| `sonar::kit_dolphin_os`, `sonar::kit_vi`, `sonar::kit_pad`, `sonar::kit_card` | The SDK's OS, video, pad and memory card libraries, which the Dolphin SDK kit stands on. |

There is no kit for JSystem's J3D or for HSD.

A kit compiles what its middleware draws from (display lists, shapes, model trees) into the render module's models,
textures and materials once: at import, where the data is in the game's files, or at first use, for the executable's
own data and for the lists the game builds, found again by content. Each tick it records instances of them. The emu64
kit works this way: it compiles each display list into a program kept by content, and records each task's draws from
those programs. JSystem's 2D is the exception: the J2D kit records each quad or line as a view, a frame mesh and a
draw of its own, and the font kit gathers glyphs into runs, each recorded as one draw.

[Kits and formats](kits-and-formats.md) describes each kit's API.

### Game seam files

A game file that calls GX directly, outside any middleware, is a seam file. The port substitutes a file of its own,
by a replaced unit or an override, which describes the same drawing to the render module: a GX state block becomes a
material made once, and the draws use it by handle
([From GX calls to a combiner](rendering.md#from-gx-calls-to-a-combiner)).

Display lists the game builds while it runs (GD, `GXCallDisplayList`) are data. A kit decodes them with the stateless
decoder in `formats/gx` and records what they ask for as the render module's own operations: an EFB copy becomes a core
copy ([Copies](rendering.md#copies)). They are never replayed as console commands. The seam audit lists the files that
build such lists as the `list` kind. sonarlib defines no GX function: the port supplies the ones its `list` files call.

The SDK's other calls in game files need no edit. `OSReport` writes to the log, the cache operations do nothing, and
the threads, message queues, alarms, retrace waits and pad reads run on sonarlib's modules through the Dolphin SDK kit.

### Materials

Each GX material, a seam file's or a kit's, becomes a classic material that the GPU sink compiles into native shaders
of its own. By design a material is never interpreted on the GPU. As built, a general shader still draws a material in
the cases [How the GPU sink draws it](rendering.md#how-the-gpu-sink-draws-it) lists, among them every material while
`sonar.video.specialized_shaders` is off. The general shader is an interpreter, which goes against the library's
design: a temporary fallback, planned for removal together with that setting. A port must not rely on it, and it is
never an option for weaker hosts.

### Platform glue

The port's glue, by convention in `adapter/`, is its own code around the game:

- It starts the library (`sl_init` with the game's ID), the window system, the renderer and the runtime, and runs the
  game's main loop on a game thread that waits for each tick
  ([Game-thread mode](time-and-frames.md#game-thread-mode)).
- It mounts the package the importer wrote as `game:` ([Assets and the importer](#assets-and-the-importer)).
- It sets the Dolphin SDK kit up before the game's first SDK call, and gives the kits what they need, such as emu64's
  memory and static ranges.
- It records the frame's begin and submit where the game's frame begins and ends, so every kit records into the frame
  that is open.

[Windows and input](windows-and-input.md), [Files and saves](files-and-saves.md) and [Audio](audio.md) cover the
platform parts.

### The Dolphin SDK kit

`sonar::kit_dolphin_sdk` defines the SDK's functions once, under their own names with C linkage, on sonarlib's native
modules. It is thin glue, not hardware emulation: each library maps onto a module.

| SDK library | Stands on |
|---|---|
| OS, os_alloc | Core `os`, through `kits/dolphin_os`: threads, message queues, alarms, interrupts and the SDK's heaps |
| VI | The runtime's retrace clock, through `kits/vi` |
| PAD, SI | Core `input`, through `kits/pad` |
| CARD | The save store, through `kits/card` |
| DVD | The mounted package, `game:` by default |
| AR, ARQ | Host memory of ARAM's size |
| AI | Core audio's frames |
| DSP | A microcode a kit registers with `sl_dolphin_sdk_set_dsp` |
| MTX | C, in the console's order of operations |
| EXI | No device answers; `EXIGetType` gives the types the port sets with `sl_dolphin_sdk_set_exi_type` |
| GBA | No device on any channel |

A port links the kit and defines none of these functions, and the game's calls to them stay unchanged. GX is not in
it. The kit is a static library in every build, the shared one too.

```c
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

sl_dolphin_sdk_desc sdk = {SL_SIZE(sl_dolphin_sdk_desc)}; /* 24 MB main memory, 16 MB ARAM, disc "game:" */
if (sl_dolphin_sdk_init(&sdk) != SL_OK)
    return 1;
```

`sl_dolphin_sdk_init` keeps the desc, once, on the main thread before the game's first SDK call; without it the SDK's
init functions take the defaults. The SDK's own init functions start what they stand on: `OSInit` creates main
memory, and `VIInit`, `PADInit` and `CARDInit` start their kits. A port sets the pad kit up through the desc
(`pad_tick_view`), not with `sl_pad_init` ([The SDK's PAD calls](windows-and-input.md#the-sdks-pad-calls)).
`sl_dolphin_sdk_shutdown` stops what they started.

Two checks keep the game and the kit in agreement. `sonar/kit/dolphin_sdk/layout_check.h`, included by one C unit of
the port's tests after the decompilation's SDK headers, asserts at compile time that the game's SDK structures have the
kit's sizes and field offsets; `SL_DOLPHIN_SDK_CHECK_NO_OS` and its relatives skip a library the headers lack.
`sl_port.py sdk`, given the kit's library, lists each SDK function the game calls that nothing defines.

The matrix library computes in the console's order, with `fmaf` where the console's paired-single code fused, but takes
`sinf`, `cosf` and `tanf` from the host's C library and computes reciprocal estimates exactly, so some results can
differ from the console's in the last place.

## The GX front end

sonarlib's source tree holds a GX front end, `sonar/dev/gx_frontend.h` (target `sonar::gx_frontend`), which reads GX
command streams, the bytes a game writes to its FIFO, and records native frames from them, draw by draw. It is
development scaffolding outside the version promise, in sonarlib's build tree only and never installed. sonarlib's
tests use it as a reference: for Dolphin's FIFO logs, and for differential tests that draw the same frame both ways. It
is also an aid while a system is brought up.

It is not a way to port a game. A player's build never links it, and a new port does not link it even to boot: a file
that calls GX becomes a seam on a kit from the port's first build. [Testing a port](testing.md) describes the rest of
the development API.

## 64-bit and endianness

GameCube code assumes 32-bit pointers, big-endian data loaded in place, and its compiler's type rules. sonarlib
handles the parts that are the same in every game. The integers that hold addresses are in the game, and the
`host64` rewrite pass types them for the host; the structures read from files are in the game too, and the port fixes
them with portability edits.

sonarlib is tested on 64-bit little-endian hosts. 32-bit hosts are targets of the build but are not tested, and a
big-endian host fails at configure.

### Types and compiler rules

The game's units build against the host's C and C++ libraries. Where the console's library gives other results and a
game depends on them, the port compiles the decompilation's own code for it, MSL's math functions and `rand`, and
`sonar/legacy/libm.h` and `libc.h` give those functions names of their own, so the game reaches MSL's code and the
rest of the process keeps the host's. sonarlib holds only what the console's compiler supplied, which no
decompilation contains: its extensions and intrinsics, its type rules and its runtime's helpers, whose decompiled
source depends on the console's sizes and sections.

| Problem | What sonarlib does |
|---|---|
| The decompilations define `s32` and `u32` as `long`, which is 64 bits on Linux and macOS. | `sonar/legacy/types.h` defines the console's typedefs at fixed width, with `s64` and `u64` as `long long`, and takes `size_t` and `uintptr_t` from the host. A port includes it in place of the game's typedefs, through a guard in each header that defines them or a shadowed header. |
| Plain `char`'s signedness is a per-unit flag of the original build. | `sonar_decomp_add_units` applies each unit's signedness from `objdiff.json`. |
| Decompiled C is older than C23, which made `f()` mean `f(void)` and is the default of newer compilers. | `sonar_decomp_add_units` compiles C units as `gnu17` on GCC and Clang. |
| CodeWarrior's extensions and intrinsics: `__declspec(section)`, `__declspec(weak)`, `__cntlzw`, `__fres`, `__fmadds` and their kin | `sonar/legacy/compiler.h`, which `sonar::legacy` includes before each game unit, gives each the console's result on GCC and Clang. `__MWERKS__` is not defined, so code that tests it takes its other branch. A `.ctors` entry is rewritten by the overlay ([CodeWarrior's runtime and static initializers](#codewarriors-runtime-and-static-initializers)). |
| Undefined behavior the original compiler did not exploit: signed overflow, a pointer moved by a negative unsigned index such as `&p[-sizeof(header)]`, punning through pointers, null checks after a dereference or of `this` | `sonar::legacy` compiles the game's units with `-fno-strict-overflow -fno-strict-aliasing -fno-delete-null-pointer-checks`, and makes casts between pointers and narrower integers errors. `-fno-strict-overflow` is `-fwrapv` and `-fwrapv-pointer`: on a 64-bit host the index adds 2⁶⁴ less the size, which reaches the header only as pointers wrap, and Clang otherwise marks an unsigned offset as not wrapping. |
| A class's `operator new` that returns null when its pool is full, which the games' code tests. CodeWarrior tests the result before it runs the constructor; GCC and Clang assume an `operator new` not declared `noexcept` never returns null, and construct at null. | `sonar::legacy` compiles the game's C++ units with `-fcheck-new`, which tests it as CodeWarrior did. |
| The C library's `rand`: the host's runs to its own `RAND_MAX`, 2147483647 on glibc, where the console's MSL runs to 32767, so a game that scales its result or indexes a table by it reads past the table. | `sonar/legacy/libc.h` renames `rand` and `srand` to `sl_legacy_` names, as `libm.h` renames the math functions, so the game's calls reach MSL's `rand.c`, which the port compiles, and sets `RAND_MAX` to 32767. A missing definition fails to link. |
| `memcpy` between overlapping bytes. The console's, CodeWarrior's runtime's, copies backwards when the destination lies above the source, so the bytes move as `memmove` moves them; the host's may copy in either order. | `sonar/legacy/libc.h` makes `memcpy` the host's `memmove` in the game's units, which gives the console's bytes. The port compiles neither the runtime's `memcpy` nor MSL's `memmove`. |
| A copy past an array into the rest of its structure, which the console's memory allowed | `sonar/legacy/compiler.h` takes `_FORTIFY_SOURCE` down to 1 where a toolchain sets it higher, so the C library checks the whole object and the copy goes through, as on the console. Level 2 and above check each array alone and abort. |
| Two unsequenced changes to one value, such as `a[i] = i++`, done in the order CodeWarrior's code shows, which GCC or Clang may change | GCC's `-Wsequence-point` and Clang's `-Wunsequenced` find them. A portability edit spells the console's order, or a test of the port holds it, until the decompilation spells it sequenced. |
| Size assertions fail once pointers widen. | The port leaves them out in its shadowed header or override. |
| A structure that holds pointers has padding on the host that the console's had not. | Code that sets each field leaves the padding as memory held it; a port clears what it compares or saves. |
| An alignment attribute below 16 bytes on a global array of 16 bytes or more, such as `ATTRIBUTE_ALIGN(4)`. Clang lets it lower the 16 that x86-64's ABI gives such an array, while a unit that sees only the array's sized `extern` stores to it as if 16-aligned and faults. GCC's stores take any alignment, and an `extern` without a size or with the definition's attribute gives Clang's none. | Where every use of the macro is on a variable, which a port checks in its decompilation, the port defines it in its shadowed `types.h` as at least 16, `__attribute__((aligned((n) > 16 ? (n) : 16)))`, and the padding moves no field. Where a use is on a type or a field, the port shadows the header of each such array to give its `extern` the definition's attribute. |

`sonar::legacy` is for GCC and Clang only; with MSVC it adds nothing.

### Data

| Problem | What the port does |
|---|---|
| Big-endian assets read in place | The importer converts them to the host's layout once, at import ([Assets and the importer](#assets-and-the-importer)). |
| The game's own byte swaps, written for a big-endian CPU: little-endian data turned to and from the CPU's order, such as a protocol's packets, a cipher's words or files kept little-endian | Each swap is named by what it means, in the override of the game's helper. A swap between little-endian data in memory and the CPU's order becomes `sl_load_le16` or `sl_load_le32` (`sonar/endian.h`), a swap on the console and nothing on a little-endian host, and the importer leaves that data as it is. A helper that reads a native value byte by byte is given the console's result. A swap of a value the game put together from bytes itself, the same on any CPU, stops being one once the helper is a load, so the function that calls it is overridden to read as the console does. Code that runs over a buffer as whole words in the CPU's order, as a cipher does, reads and writes them in the console's, with `sl_load_be32` and `sl_store_be32`, so the bytes it gives are the console's. Each swap's operand tells the kinds apart: a field of memory is the first. A swap whose result the CPU does not read, a number the console gave another system swapped, stays a swap through `sl_bswap16` and its relatives. |
| Structures in the console's layout, in files or saves | A schema describes the console's layout, and `sonar_add_schema` writes converters both ways ([The host tools](building.md#the-host-tools), [File formats](file-formats.md)). A file whose structures point to one another is laid out again at the host's sizes by `sl_schema_walk` at import ([Assets and the importer](#assets-and-the-importer)). |
| Big-endian data an interpreter walks, whose fields the importer cannot find | It stays in the console's bytes, and each read goes through `sl_load_be16` and its relatives in `sonar/endian.h`. |
| `u32` variables, fields and parameters that hold pointers | The `host64` pass widens them ([The host64 pass](#the-host64-pass)). Where the field is in a file, the importer widens the layout. |
| Reads and writes of a record at a raw offset, `*(u32 *)((u8 *)p + 0x10)`, and allocations of its console size | The `layout` pass names the field or the record ([The layout pass](#the-layout-pass)); what it cannot name takes a portability edit. |
| Buffers the console's linker placed at 32 bytes, which a disc read's DMA needs and the game may check | The `layout` pass aligns the game's arrays and records of static storage of 32 bytes or more to 32 ([The layout pass](#the-layout-pass)). |
| Floats converted to unsigned integers, which the console's runtime gave 0 below 0 and all ones past the range | The `convert` pass calls the console's conversion where its compiler did ([The convert pass](#the-convert-pass)). |
| Floats converted to signed or narrow integers, which the console's `fctiwz` saturated at the signed 32-bit range | The `convert` pass converts them by `sl_fp_fctiwz_i32`, which gives `fctiwz`'s integer ([The convert pass](#the-convert-pass)). |
| A value's bytes read at another width than they were written: a color's word read as its four bytes, `((u8 *)&word)[3]`, bytes copied into a word, a union of a word and its bytes | `sonar_port_puns`'s test lists each and fails on any a review has not read ([Byte-order puns](#byte-order-puns)); a portability edit builds the console's value by value. |
| Pools the game sizes in console bytes for structures that are larger on the host | The `layout` pass says the console's size of each record allocated from one, and the pool's allocator counts it, so the pool fills where the console's did ([Pools](#pools)). A portability edit grows the pool's own memory; `sl_mem_scale_size` in `sonar/mem.h` scales a size by a ratio. |
| Integer division by zero, and `INT32_MIN / -1`, which give a result on the console and trap on x86 | `sl_int_divw`, `sl_int_divwu` and their remainders in `sonar/legacy/math.h` give the console's results. |

### The host64 pass

A matching decompilation keeps addresses in 32-bit integers, because the original did, and its authors add more as
they match. On a host whose pointers are wider, `host64` types each integer that holds an address as the port's
address type, so no address is cut short, and it does so again at every build, so it keeps up with upstream without
an edit to carry. On a 32-bit target it finds nothing and edits nothing.

- **Every declaration of an address slot is retyped**, in the headers and the definition alike: a variable, a field,
  a function's parameter or result, an array's element or a pointer's pointee whose integer holds an address becomes
  `uaddr`, or `saddr` where it was signed. A slot holds an address when an address reaches it and something uses it
  as one. An address comes from a pointer cast to an integer or a read of an integer of the address type, and an
  integer cast to a pointer with no address in sight counts as one; it reaches a slot through assignments, calls and
  returns, and through a virtual function's overrides. A use is a cast of the slot's integer to a pointer, a store
  of it into an integer as wide as a pointer, such as `saddr`, or an argument a variadic function reads as an
  address: by a literal printf format's `%s`, `%p` or `%n`, by any of a scanf's, and every argument where the format
  is not a literal. A use carries back to the slots the value came from. So an id from a getter of the address type,
  or a pointer's low bits kept as a key, stays 32 bits, and the decompilation's cast through the address type,
  `(void *)(saddr)id`, ends the chain.
- **A cast of a pointer to a 32-bit integer** becomes a cast to the address type. Where the value goes into storage
  outside the decompilation, such as an SDK function's parameter or a variadic argument read as a number, or into a
  slot never used as an address, it narrows explicitly: `(u32)(uaddr)p`.
- **A cast to a pointer of an integer that holds no address** is spelled through the address type, `(T *)(uaddr)e`,
  and the report lists it as an address from 32 bits.

The port declares `uaddr` and `saddr`, as `uintptr_t` and `intptr_t`, in a header the units read, such as its shadow
of the game's types header; `[rewrite.host64]` names them otherwise. An edit spells the name where every unit the
pass parses that reads the file has declared it by then, and the compiler's `__UINTPTR_TYPE__` or `__INTPTR_TYPE__`
elsewhere. Another of the port's files that includes an edited header declares the name first. MSVC has no such
names, and the pass is for GCC and Clang.

It edits only the decompilation's files. These it reports and leaves: a site in a macro's expansion, in a template,
in an override or another of the port's files, or in a file `keep` names; a field in a union, and a bit-field; a
pointee slot joined to storage outside the decompilation; and an address read out of bytes that are not an integer's,
such as `*(u32 *)(buf + 8)`, which the port fixes with the data's layout. Its report, `sl_port/rewrite/host64.txt` in
the build directory, lists each with its file and line, along with the names declared beside an address slot in one
declaration (`u32 a, b;`), which are widened with it.

A port makes it an option, on for a 64-bit host and off for a 32-bit one:

```cmake
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(mg_host64_default ON)
else()
    set(mg_host64_default OFF)
endif()
option(MG_HOST64 "Type the game's address integers for a 64-bit host" ${mg_host64_default})
set(MG_REWRITE "")
if(MG_HOST64)
    list(APPEND MG_REWRITE host64)
endif()
sonar_port_read(PREFIX MG PORT "${CMAKE_CURRENT_SOURCE_DIR}" REWRITE ${MG_REWRITE})
```

A port's gate can run `sl_port.py rewrite --out build/sl_port --pass host64 --check build/compile_commands.json`,
which fails if a unit, as it compiles, still converts an address through a 32-bit integer.

### The layout pass

A decompilation reaches into records by the console's offsets where its authors have not yet named the field, as in
`*(u32 *)((u8 *)this + 0x10)`, and allocates them by the console's sizes, as in `operator new(0x24)`. Once `host64`
widens a field, or a pointer sits in the record, the host's offsets and sizes differ from the console's, and such code
reads the wrong field or allocates too little. `layout` lays out each record the way CodeWarrior did, finds the field
at the offset, and names it, at every build, so it keeps up with upstream.

- **An offset at a field's start** becomes `__builtin_offsetof(T, designator)`, where `T` is the record the pointer
  points to and the designator may go through nested records and array elements: `(u8 *)p + 0x20` becomes
  `(u8 *)p + (__builtin_offsetof(Actor, pos[2]))`.
- **An index into a record cast to an array of elements** becomes the field's offset over the element's size:
  `((u32 *)&holder)[3]` becomes `((u32 *)&holder)[(__builtin_offsetof(Holder, pairs[1].b) / 4)]`.
- **A size given to an allocator** that is a whole number of the record's console size becomes `sizeof(T)`, or
  `(n * sizeof(T))` for an allocator of one argument. The allocators are `operator new`, `operator new[]`,
  CodeWarrior's `__construct_new_array`, `malloc`, `calloc` and `realloc`, and those the port names in
  `[rewrite.layout] allocators`.
- **A scalar read at a record's start through a cast of its pointer**, `*(u16 *)entry |= 2`, where the console has
  the record's first field and the host, which puts a vtable pointer first, has that pointer, becomes the field's
  offset: `*(u16 *)((char *)(entry) + __builtin_offsetof(Entry, flags)) |= 2`. Only a field of the read's size and
  kind at offset 0 on the console that the host places elsewhere is named; any other such read stays.
- **A count of bytes given to a function that takes one**, over pointers or records the host sizes otherwise than the
  console, becomes a count of the same objects by `sizeof`: `memset(table, 0, 0x1000)` over 1,024 pointers becomes
  `memset(table, 0, (1024 * sizeof(void *)))`, and `memcpy(slot + 1, slot, (count - lo) * 4)` becomes
  `memcpy(slot + 1, slot, (count - lo) * sizeof(void *))` ([Counts of bytes](#counts-of-bytes), below).
- **An allocation from one of the game's pools** of a record the host sizes otherwise is told the console's size,
  `(sl_mem_console_size_next(sizeof(Enemy), 0x2c), new Enemy(3))`, so the pool counts the console's bytes
  ([Pools](#pools), below).
- **A function a source file defines `inline`** where its class or a header declares it without, as
  `inline TDrawableModel::~TDrawableModel() {}`, loses the `inline`. CodeWarrior gave such a function a weak copy that
  every unit links, and with a class's key function, the first virtual function the class neither defines nor
  declares inline, the class's vtable too. The host's C++ ABI emits an inline function only where its unit uses it,
  and Clang emits no vtable for another unit where the key function is defined inline, so other units fail to link.
  One defined inline in more than one file stays, and is listed.

The console's layout is CodeWarrior's: the bases in order, each at its whole size, and an empty base at none; the
vtable pointer is the first base's when that base has one, and otherwise sits where, among its fields, the class
declares its first virtual function; pointers and `long` are 4 bytes, `long double` 8, an enum 4 and a pointer to a
member function 12. Checked against Phantasy Star Online's decompilation, every one of its 1,396 classes whose
constructors store a vtable gets the offset they store it at, and every one of its 1,546 size assertions holds.

These it reports and leaves: an offset inside a scalar field, at the vtable pointer, in padding, at or beyond the
record's end, or in a bit-field; an offset spelled by a macro or met in a template; a sum of integers with no record; a
record with a virtual base, or one it cannot lay out; and a size of whole records given to a function not known to
allocate, or of more than one record to an allocator of more than one argument. An offset inside a field most often
means the decompilation has a function on the wrong class, and one beyond the record that the record is declared short;
both are for the decompilation to fix. The report, `sl_port/rewrite/layout.txt`, lists each with its file and line, and
the records with a vtable pointer at the offset the pass placed it.

#### Counts of bytes

The console's code clears, copies and compares objects by counts of the console's bytes: a table of 1,024 pointers by
`0x1000`, its entries past a slot by `(count - lo) * 4`. A host's pointer is 8 bytes, so the same count reaches half
the table, and a sorted table loses and doubles entries. Nothing fails where it happens: the bytes are inside the
object. The pass judges every call of a function that takes a count of bytes: the C library's `memcpy`, `memmove`,
`memset`, `memcmp`, `bcopy` and `bzero`, their `__builtin_` forms, and the game's own that the port names in
`[rewrite.layout] byte_counts`, each with its arguments' roles:

```toml
[rewrite.layout]
# copy_bytes(dst, src, bytes) and clear_words(dst, value, bytes).
byte_counts = ["copy_bytes(p, p, n)", "clear_words(p, -, n)"]
```

At a call, each pointer argument is followed through its casts to what it shows of the bytes it points at: each type
it has on the way, so the one under a cast to `void *` or to bytes too, and an array's element for an array. A function
that hands its own `void *` and count on shows no objects there; its callers do, and their calls are judged once the
port names the function.

- **Bytes of no type**, a `u8` buffer, a file's or a packet's bytes, and **objects both size alike** are counted as
  the console counted them: the count stays.
- **A count built on `sizeof`** stays: the host's compiler makes it.
- **Pointers, or records that hold one,** which the host sizes otherwise: the count must be of whole objects. Each of
  its terms that the console's size of one divides is named by `sizeof`: a literal, `0x20` to `(8 * sizeof(void *))`;
  a product's literal factor either way round, `n * 4` and `4 * n`; a shift, `n << 2` to `(n) * sizeof(void *)`; a
  record's count, `8` to `sizeof(Node)`. A count is the sum of its terms, through both values of a condition, through
  a local variable the function sets once and reads at such calls alone, whose one value is the count that is named,
  and through the function's own parameter where `byte_counts` names the function.
- **A run of a record's members**, a constant count from the address of one member and past it, or from the record's
  start and short of it, as `memset(&state->head, 0, 0x14)`: named by where the run ends,
  `(__builtin_offsetof(State, kept) - __builtin_offsetof(State, head))`, or `sizeof(State)` at the record's end,
  where the host puts the same members in the run as the console did. A run both size alike stays.
- **Two pointers** of a copy or a comparison must show the same sizes: where one shows objects the host sizes
  otherwise and the other shows bytes of no type, the first's objects are the ones counted.

Any other count is a fault: one the console's size does not divide, one a macro spells, a variable the function sets
twice or reads elsewhere, a parameter of a function `byte_counts` does not name, a run that ends inside a member, a
copy between objects the host sizes apart or between such objects and ones that keep their size, a count the host
would make longer than the variable the pointer is the address of, and any such count in an override's text or the
port's, which its author spells by `sizeof`. The report
lists each with its file, line and reason under "such counts the pass cannot prove count whole objects", and
`rewrite --faults` fails on it. The decompilation fixes one by spelling the count by `sizeof`; where a review finds
the count is of bytes and of no objects, as a heap's arena cleared by the size it was allocated at, the port names it
in `[rewrite.layout] bytes`, as the report keys it, its reason in a comment above:

```toml
[rewrite.layout]
# The pool's whole arena, by the size the allocator gave: its nodes are laid in it by their addresses.
bytes = ["src/game/heap.cpp Heap::Heap memset: size"]
```

A `bytes` entry that names no such call is a fault too, so that a review leaves with the code it reviewed. The report
also lists each function that gives its own pointer and count to one of these functions and that `byte_counts` does
not name, for the port to name; the report's counts say how many calls the pass judged and how each kind came out. A
change to `bytes` alone parses nothing again; one to `byte_counts` parses every unit.

The rule proves sizes, not places: a record the host sizes as the console does but whose fields the host moves is
counted alike, and the reads of its bytes are the next rule's, below. Bytes of no type on both sides of a call are not
judged at all, whatever objects the caller keeps in them. A count named `sizeof(T)` is the host's whole record, the
padding at its end included: where the pointer shows storage that is no object of `T`, as bytes allotted by a formula
for a record that ends in an array of one, the pass does not see how much storage there is, and it is for the port to
see that it holds the host's record. A count made longer than the variable whose address the call takes is a fault.

#### Pools

Some games carve records from pools of their own, a heap of a fixed size made at boot whose allocator counts the
console's bytes, and their play depends on where a pool fills: an effect, an enemy or a message the pool refuses is
not made. A host's records are larger, so the same pool fills sooner, and one a portability edit grows fills later.
The pool fills where the console's did when its allocator counts each record at its console size. The port names the
allocators in `[rewrite.layout] pools`, the size argument's role `n` and any other's `-`:

```toml
[rewrite.layout]
# The game's pools; the allocator's override counts the console's bytes.
pools = ["Heap::alloc(n)"]
```

A function that gives its own integer parameter, under its casts, to a pool's allocator as the size is one too: a
class's `operator new` that allocates from the pool, and a wrapper of the allocator. Before each allocation from one
of them of a record whose console size differs from the host's, the pass says the console's size by
`sl_mem_console_size_next` (`sonar/mem.h`), and the file includes `sonar/mem.h` first:

- **A new-expression of a class whose `operator new`**, its own or a base's, is a pool's:
  `new Enemy(3)` becomes `(sl_mem_console_size_next(sizeof(Enemy), 0x2c), new Enemy(3))`.
- **A call of a pool's allocator given `sizeof` of a record** as the size: the same around the call.

The allocator, the port's override, reads the size by `sl_mem_console_size(size, scale)`, which gives the console's
size when the one said is for an allocation of `size` bytes and `size` otherwise, as for a buffer of bytes, which both
count alike. It counts that size in the pool and calls `sl_mem_console_size_done` once it gives the block, before the
record's constructor runs and allocates on its own. How the pool holds the host's larger record in the console's count
is the override's: a pool whose nodes it places at `scale` times the console's offsets, in memory `scale` times the
pool's size, holds each record in a slot of `scale` times its console size. A host of 64 bits lays a record whose
scalars are aligned to their size out in at most twice its console size, so a scale of `sizeof(void *) / 4` holds
every such record ([Threads and memory](threads-and-memory.md#arenas-and-heaps)). The library checks each record
against its slot: one the slot does not hold is counted at the fewest bytes whose slot holds it, never written past
nor refused, logged as an error and counted by `sl_mem_console_size_overruns`, which the port's tests expect to be 0.
The size said is per thread.

An allocation in an override's text is said in the copy of it the tree holds; the override stays as its author wrote
it. One a macro's body spells is said in the body, read from the body's text, by `sizeof` of the type as the body
spells it, a parameter's name too, once for all the macro's uses where each allocates a record of one console size:
`#define MAKE(T) new T(owner)` becomes `#define MAKE(T) (sl_mem_console_size_next(sizeof(T), 0x34), new T(owner))`.
One a use's argument spells is said in the argument.

The report lists the allocators it found, under "functions that allocate from a pool [rewrite.layout] pools names, or
give their own size to one", each allocation it said the size before, with both sizes, and those it cannot: a macro's
whose uses allocate records of other console sizes, one in the port's other text, which its author tells by
`sl_mem_console_size_next` itself, and one of a record with no name to spell. A new-expression of a single record by
the global `operator new`, `::new` or a placement's is not a pool's. Every allocation from a pool is counted, under
"edits": those of a record both size alike, of one the host sizes otherwise, whose count is the sizes said and the
allocations left together, and of a size that is not one record's, which the report lists with the size's text under
"allocations from a pool of a size that is not one record's": an array's, by a class's `operator new[]` over the pool,
a constant and one computed, which the pool counts as the host's bytes. A change to `pools` alone parses nothing again.

The pass also aligns the game's data as the console's linker placed it. Every definition of static storage in the
decompilation's text, a global, a class's static member or a static local, whose type is an array or a record of at
least `aggregate_alignment` bytes on the host as the decompilation declares it, 32 by default, and aligned below that
takes `__attribute__((aligned(32)))` just past its declarator: `u8 buffer[0x800];` becomes
`u8 buffer[0x800] __attribute__((aligned(32)));`. The game's code may hand such a buffer to what needs 32 bytes, as a
disc read's DMA does, and check it, as Phantasy Star Online's ADX reads do. GCC aligns these itself on x86-64, so the
rule moves nothing there; Clang aligns them to 16 at most. A variable aligned by an attribute of its own keeps it, as
GCC keeps it, and an override aligns its own. The report lists, as aggregates the rule leaves, a declaration spelled by
a macro and a class template's static member whose type the template's arguments give, which each instantiation sizes;
such a variable takes a portability edit where its code needs the alignment. The size is the type's before `host64`
widens it: an array of 32-bit slots that `host64` widens to the size, a table of addresses and not a buffer, keeps the
host's alignment, where GCC aligns it to 32 as well. `aggregate_alignment = 0` turns the rule off. The pass's edits
are made at every build, so `--check`, which fails on any edit, does not take the pass, and says so in a line.

The pass lists each cast, in a function of the decompilation's text, of a variable's address or of an array that
decays to it to a pointer to a type larger than the variable: `(Pair *)&first_half` or `(Date *)&local`, and through a
pointer to bytes on the way, `(Date *)(u8 *)&local`. The console's linker placed a unit's globals one after another,
and the game's code reaches those after a global through its address, as Phantasy Star Online's loading screen reads
a table of texture names as a record of the names and the vertices after them; a local given as a larger record is
written past. The host places neither there, so each such access is out of bounds. A cast of a pointer's value is not
listed, as no variable's size bounds it, and neither is one in an override's text or the port's, which reads as its
author writes it. A port fixes each with an override that reads the bytes the console read. Where a review finds the
code stays in the variable's bytes, as a function of a class called on a local that touches only its first field, the
port names the cast in `[rewrite.layout] in_bounds` as `<file> <function> <variable>`, the file from the
decompilation's root and the function with its classes, its reason in a comment above:

```toml
[rewrite.layout]
# Menu::reset clears the first word alone, the label's.
in_bounds = ["src/game/menu.cpp Menu::open label"]
```

The report lists the casts and the reviewed ones apart. `sl_port.py rewrite --out build/sl_port --pass layout --faults
build/compile_commands.json` fails on each cast neither an override nor `in_bounds` takes, and on an `in_bounds`
entry that names no cast, so that a review leaves with the code it reviewed; a port's gate runs it. The build prints
the count and goes on. A change to `in_bounds` alone parses nothing again.

The pass also checks each object the game reads as another type than it declares: a placement read as a window's
descriptor, a table of words read as one, a model read through a pointer member typed as another kind of model. The
console's code agreed on where each field lay as CodeWarrior laid both types out; on the host a pointer takes 8 bytes,
aligned, and fields after it move, so the two types' fields meet elsewhere or not at all, and the code reads a float as
a pointer's half. The pass follows every object of static storage, and every object a call passes by a byte or `void *`
pointer, as the `puns` check follows it: through casts, byte and `void *` pointers, and calls across units, and into a
method called on it through a cast to an unrelated class, as `((TLobby *)&header)->bswap_vec3()`, where the method's
reads of its own members and its casts of `this` are reads of the object. Each type the object is read as is compared
with its own at the bytes the code reads, the fields no code names left out. A read whose fields meet the object's on
the console and not on the host is a finding:

- **A variable of static storage read as one other type, of its size,** is declared as that type in the build's tree,
  its initializer's values placed where the console had them: `WindowPlacement place = {1.0f, 2.0f, 0.5f, 0, 3};`
  read only as a `WindowDescriptor` becomes `WindowDescriptor place = { { 1.0f, 2.0f }, 0.5f, 0, (unsigned int)(3) };`.
  An array of words becomes as many of the type as its bytes hold, each word's bits read as the field they fill:
  `void *layout[5] = {(void *)0x439c0000, ...}` read as a 20-byte descriptor becomes
  `WindowDescriptor layout[1] = { { { 312.0f, ...`. The declarations in other units change with it, and each unit that
  declares it includes the type's header.
- **A step past a record by its console size**, `rows += 8`, given to code that reads the step as that record, becomes
  `rows += sizeof(Row)`.
- **A pointer member typed as one record whose object the code reads through another**, `model->chunk_model->r` where
  `chunk_model` holds a Ginja model, at a field a host pointer moves, is listed: no declaration says which record the
  object is. Where `[rewrite.layout] data` names the read with the type its object is, the read becomes that type's
  member at the bytes the console read, `((SceneModel *)(model->chunk_model))->center[0]`, and the file includes the
  type's header; a read that is that type's already, or that meets one scalar of the same kind at the same bytes on
  both, is listed as reviewed and left.
- **A count of bytes into an object a call passes by a byte or `void *` pointer**, `*(s32 *)((char *)p + 0xd4)`, at
  which the console has a field of the read's size and kind and the host has another member, is a finding. Where every
  call the walk sees passes a whole record, and the records share a base at their start that holds that field, the
  count becomes the field's offset in the most derived such base, `(char *)p + (__builtin_offsetof(Chara, hp))`, and
  the file includes the base's header; otherwise it is listed.
- **Byte storage cast to a record**, `((Header *)(work + 8))->flags` where `work` is a `u8[0x40]`, is a finding only
  where the host's layout of the record, to the bytes the code reads, outgrows the storage; a read the host's layout
  still fits is counted and left.
- **Any other read**, of a variable read as two types, of one whose initializer cannot be placed, or of an object the
  code passes by pointer, is listed.

Two shapes are no finding: a union's member read as another of its members, which the union declares the object may
be, and a method called on an object through a cast to the class its pointer names, a base of it or a class derived
from it, whose reads are that hierarchy's own.

A cast of a pointer with no object behind it, such as a parameter's, says only what the code takes the object for,
so it is a finding only where a field meets one value of the same kind on the console, and never within one class
hierarchy, where a pointer typed as one class may hold any class derived from their shared base. A read in an
override's text, or the port's, is listed apart and not a fault: its author writes it for the host. A port fixes a
listed read with an override that reads the object as the host lays it out, or, where a review finds it safe, names
it in `[rewrite.layout] punned` as `<file> <function> <what>`, as the report keys it, its reason in a comment above:

```toml
[rewrite.layout]
# The scene's model is a Ginja model whose center no code reads through the chunk's view.
punned = ["src/game/scene.cpp Scene::bounds SceneModel.center through model"]
# The chunk model member holds a scene model: its radius is the scene model's center's first float on the console.
data = ["src/game/rock.cpp Rock::Rock ChunkModel.r through chunk_model as SceneModel"]
```

`rewrite --faults` fails on each listed read none of them names, and on a `punned` or `data` entry that names no read.
A change to `punned` or `data` alone parses nothing again.

`__builtin_offsetof` of a class that is not standard-layout makes GCC and Clang warn `-Winvalid-offsetof`; the class
has no virtual base, so the offset is the one their ABIs give, and `sonar_decomp_add_units` adds
`-Wno-invalid-offsetof` to C++ units when the port runs the pass. MSVC has no `__builtin_offsetof`, and the pass is
for GCC and Clang, like `host64`. A port makes it an option, and runs it on every host, since a pointer widened by
`host64` and the host's own alignment both move fields:

```cmake
option(MG_LAYOUT "Name the fields the game reads at the console's raw offsets" ON)
if(MG_LAYOUT)
    list(APPEND MG_REWRITE layout)
endif()
```

### The convert pass

C and C++ leave a conversion of a floating value to an integer undefined when the value is past the type's range, and
each compiler gives its own. CodeWarrior's compiler converted two ways. To an unsigned 32-bit integer, it called its
runtime's `__cvt_fp2unsigned`, which gives 0 below 0 and `0xFFFFFFFF` from 2³² up and for a NaN; x86-64 gives 0 for
-0.5 but `0xFFFFFFFF` for -1.5, and wraps from 2³² up. To a signed integer of 32 bits or fewer, or an unsigned one of 8
or 16 bits, it used the `fctiwz` instruction, which saturates at the signed 32-bit range, a NaN giving `0x80000000`,
and kept the integer's low bits; x86-64 gives `0x80000000` for any value out of that range, so `(s16)3e9f` is -1 on
the console and 0 on x86-64. A game that converts a speed, a timer or a color past the range sees the console's value
only through the console's conversion. `convert` makes the same conversions, at every build, so it keeps up with
upstream:

- **Each conversion in a function** to `unsigned int` or `unsigned long`, the console's 32 bits, implicit or by a
  cast, is wrapped in `[rewrite.convert] function`, `__cvt_fp2unsigned` by default: `u32 n = f;` becomes
  `u32 n = __cvt_fp2unsigned(f);`, and `(u32)f` becomes `(u32)__cvt_fp2unsigned(f)`.
- **Each conversion to a signed integer** of 32 bits or fewer, `long` included, or to an unsigned one of 8 or 16 bits,
  is wrapped in `[rewrite.convert] fctiwz_function`, `sl_fp_fctiwz_i32` by default, whose integer the type then keeps
  the low bits of, as the console's store did: `s16 n = f;` becomes `s16 n = sl_fp_fctiwz_i32(f);`. A conversion to
  `bool` is a comparison, and a 64-bit integer the runtime converts by other functions; both are left.
- **The elements of a braced initializer** convert to their fields' or elements' types, and are wrapped the same way:
  for a record of `u8` fields, `Color c = {f, g};` becomes `Color c = {sl_fp_fctiwz_i32(f), sl_fp_fctiwz_i32(g)};`. The
  pass follows a record's bases and fields, a union's first and an array's elements, and stops where braces are elided,
  an element is designated or a record has an anonymous member, which the proof then finds.
- **A compound assignment**, `n += f`, converts its result. Where its target reads again with no effect, a variable,
  a parameter or a member of one, it is written out: `n = __cvt_fp2unsigned(n + (f))`.
- **Each file** that holds a wrapped conversion includes the headers of the kinds it holds, `[rewrite.convert] include`
  for the unsigned, `sonar/legacy/runtime.h` by default, and `fctiwz_include` for the others, `sonar/legacy/fp.h` by
  default, before the line that keeps the original's line numbers; each unit that reads such a header includes the
  header's too. A unit that converts only by `fctiwz` so never reads the runtime's declarations, which a game's own may
  differ from.
- **An override's conversions** are wrapped as the decompilation's are, so a function the port carries converts as
  the console did without its author writing each call. The file in `override/` stays as written: the edits are made
  in a copy, `sl_port/tree/.port/override/<file>`, which the unit's file in the tree includes where it would include
  the override. The copy begins with a `#line` that names the override, so a compiler's message and a debugger's line
  are the override's own, and each unit that reads it includes the conversions' headers. An override with no
  conversion to wrap has no copy and compiles from its own file. A conversion the override already makes by name,
  `__cvt_fp2unsigned(f)`, stays.

The call is the console's cost, one per conversion, and `sl_fp_fctiwz_i32` is inline, a comparison or two. A constant,
which the compiler folds, is left, as the console's compiler folded it. A conversion a macro's argument spells is
edited in the argument's text; where the macro expands its argument more than once, as `ABS(x)` does, each expansion
is a conversion the proof counts, and the text is edited once. The report, `sl_port/rewrite/convert.txt`, lists the
conversions it leaves with why: one spelled by a macro's body, any other compound assignment, one in the port's text
that is no override's, as a shadowed header's, which converts itself where its values can leave the range, and one in
an initializer outside a function.

The pass proves what it found against the console's code, each kind apart. For each function of the units the port
compiles, the conversions of a kind it found, those it wraps and the calls the text already makes by name, must be as
many as the console's in that function, which the decompilation's split object of the unit holds (`objdiff.json`'s
`target_path`): its calls to `__cvt_fp2unsigned`, counted by its relocations, and its `fctiwz` instructions, counted in
the function's bytes. A function matches its console's symbol by CodeWarrior's mangling: a game's `s32` and `u32` were
the console's `long` and `unsigned long`, `l` and `Ul`, and are matched so where `sonar/legacy/types.h` declares them,
and a name a macro gives, as `sonar/legacy/libm.h` gives MSL's functions, is taken as written. A call to an inline
function, or one of internal linkage, that the console's object holds no copy of, brings the callee's conversions with
it, as the console's compiler inlined them. The report lists the functions proven, those that differ, the console's
functions that convert and match no definition, the overrides with the console's counts and their own, and the
functions with conversions that no function of the console matches, nor holds inlined, such as one the console's
linker stripped. The objects come from the decompilation's configure; the pass fails when one is missing, and the
build's depfile names each one, so a new decompilation proves again.

A count that differs is a conversion the walk missed, or one the console's compiler made another way. CodeWarrior's
inliner evaluates an inline function's argument at each use of the parameter: `clip(u32 v)`, called with a float,
converts it at the comparison and again at the return. Its optimizer converts once a value that a macro or an else-if
chain spells more than once, makes a loop's conversions as many times as it unrolls the loop, and drops those of code
that cannot run. Where a review finds the conversions found give the console's values, the port names the function in
`[rewrite.convert] reviewed`, or for `fctiwz` in `fctiwz_reviewed`, as `<file> <function> <count>`, the file from the
decompilation's root, the function's symbol and the console's count in it, its reason in a comment above:

```toml
[rewrite.convert]
# clip converts its argument at its compare and at its return: twice, from one value, which the one call here gives.
reviewed = ["src/audio/emitter.c set_parameters 2"]
fctiwz_reviewed = [
    # The loop of two at line 40 is unrolled: its one conversion is made twice.
    "src/math/reduce.c reduce 2",
]
```

`sl_port.py rewrite --out build/sl_port --pass convert --faults build/compile_commands.json` fails on a count that
differs and no entry names, on a function of the console no definition matches, and on an entry that matches no
function whose count differs, so that a review leaves once the code it reviewed changes; a port's gate runs it. The
build prints the count and goes on. A change to `reviewed` or `fctiwz_reviewed`, or to the console's objects alone,
parses nothing again. `[rewrite.convert] function` and `fctiwz_function` name the conversions, for a game whose
compiler's runtime spelled them otherwise; an empty `fctiwz_function` leaves the conversions to signed and narrow
integers as they are, unproven. A port makes the pass an option and runs it on every host, since every host converts
apart from the console:

```cmake
option(MG_CONVERT "Convert the game's floats to integers as the console did" ON)
if(MG_CONVERT)
    list(APPEND MG_REWRITE convert)
endif()
```

### Declarations that disagree

A decompilation declares a function or a variable in each unit that uses it, often as its caller's decompiler wrote
it, and a unit's declaration can disagree with the definition in another: a parameter missing, a narrow return read
as a word, a struct by value read as its address, words read as a struct's bytes. On the console the disagreement
often changed nothing, since CodeWarrior passed a struct by value as a copy's address and a callee's value filled its
register; on a 64-bit little-endian host it can change a value. GCC's LTO link compares each name's declarations
across every unit, which no compiler of one unit can: `sonar_port_declarations` adds the link and a test that fails on
any disagreement a review has not read.

```cmake
sonar_port_declarations(NAME mg_declarations TARGETS mygame_game mygame_seam
                        REVIEWED "${CMAKE_CURRENT_SOURCE_DIR}/tests/declarations.toml")
```

With GCC 15 or later, the targets' units compile with GCC's LTO bytecode beside their code, `-flto -ffat-lto-objects`,
and the programs that link them link that code, without LTO. The target `mg_declarations_link`
joins the bytecode in a relocatable link, four jobs by default and `JOBS` to change it, with `-Wlto-type-mismatch` and
`-Wodr`, and writes its diagnostics as SARIF; no program comes of it. The test `mg_declarations_link` builds it, and
the test `mg_declarations` runs `sl_port.py declarations` on what it wrote. By another compiler, the test is there and
skipped. A game of 1,600 units joins in about 3 seconds at four jobs, at a peak of 0.8 GiB.

Each warning is keyed by its kind, the name it quotes first and the files it and its notes are in: a file under the
port by its path there, one of the overlay tree by the decompilation's path it stands for. No line is in the key, so
an edit that moves a declaration leaves its entry as it was. The reviewed list holds an entry for each:

```toml
[[reviewed]]
warning = "lto-type-mismatch"
name = "is_ready"
files = ["decomp/src/main/ready.c", "decomp/src/ui/menu.cpp"]
reason = "menu.cpp reads an s32 where the definition returns u8: the upper bits are undefined on the host."
fixed_by = ["override/menu_open.cpp"]

[[reviewed]]
warning = "odr"
name = "struct MenuList"
files = ["decomp/include/ui/MenuList.h", "decomp/src/net/packets.cpp"]
count = 3
reason = "packets.cpp's specializations hold the entries as bytes, at the header's offsets and sizes."
```

`reason` is required. `fixed_by` names the port's files that give the host the original's value, when the
disagreement changes one: an override that calls through the definition's own type, or a `host64` rewrite; each file
must exist. `count`, when more than one warning has the entry's key, as GCC gives one for each of a template's
specializations, is how many. The test fails on a warning no entry names, with the entry it would take, and on an
entry no warning matches, or fewer than its count: once the decompilation agrees with itself, its entry leaves the
list. A fixed disagreement keeps its entry while the decompilation's declarations still disagree, as the override's
call through the definition's type leaves them.

### Byte-order puns

A value's bytes written at one width and read at another give the console's value on its big-endian CPU and another on
a little-endian host. `((u8 *)&color)[3]` is the console's low byte of a word, an RGBA color's alpha, and the host's
high one, its red; four bytes copied into a word and the word read come back reversed. The importer gives the assets
the host's layout, but the code that reads a value's bytes stays as the decompilation spells it.
`sonar_port_puns` adds a test that lists each such place in the code the build compiles and fails on any a review has
not read.

```cmake
sonar_port_puns(NAME mg_puns SAFE "${CMAKE_CURRENT_SOURCE_DIR}/tests/puns.toml" JOBS 1)
```

The test runs `sl_port.py puns` on the build's `compile_commands.json`, which `CMAKE_EXPORT_COMPILE_COMMANDS` writes.
It parses each unit as the build compiles it, its file in the rewrite's tree, with the overrides' bodies in place of
their originals, and the port's own units under `seam/`, `adapter/` and `importer/` as they are, since a seam reads
the game's structures too (`[puns] units` names other directories, `units = []` none; `tests/` is not walked), `JOBS`
at once (the host's processors by default, up to 8), into a cache of its own in the build's
`sl_port/rewrite/`, so a run parses only the units that changed since the last. Without libclang or the commands, the
test is skipped. A game of 1,700 units, its seams' among them, parses in about 4.5 minutes at one job, at a peak of
0.45 GiB, and is checked again in about 3 seconds when no unit changed.

A finding is one of four patterns:

| Pattern | What it finds |
|---|---|
| `cast` | A pointer or reference cast, C's or any of C++'s, or a `void *` converted where both its ends are in the expression, between types whose bytes do not line up: a character type and a wider scalar, scalars of two widths, or a structure or array that holds them. The cast's source is followed through parentheses, other casts and constant offsets. |
| `index` | Such a cast to a character pointer that is subscripted or dereferenced: a byte of a wider value. `b[0] << 24 \| b[1] << 16 \| ...` is not one, as no cast reinterprets `b`. |
| `copy` | `memcpy`, `memmove` and the copy helpers `[puns] copies` names, whose destination and source point at types whose bytes do not line up. |
| `union` | A union's member read or written whose bytes overlap another member's of another width, where the program reads or writes that member too. |

Two types' bytes line up when each scalar of one meets, at its offset, a scalar of the other of the same size, or
none: an `int` and a `float` of a size do, a `u32` and the `u8` at its offset do not. A bit-field is its bytes. A
pointer is not compared; the `host64` pass has those.

A byte or `void *` parameter is followed into its function. A call that passes a pointer to one is judged by how the
callee reads it, its casts, subscripts and copies of the parameter and those of the functions it passes it on to, up
to 8 calls deep, against the object the argument points into:

```c
static u32 word_of(const u8 *data) { return *(const u32 *)data; }
static u8 byte_of(const void *data) { return ((const u8 *)data)[3]; }

word_of((const u8 *)&word);  /* no finding: the callee reads the word it is given */
byte_of(&word);              /* index, "u8 from u32 through byte_of": the callee reads its byte 3 */
```

A callee's own reads are findings only where one of its calls passes a pointer that shows no object, a `u8 *`
variable or a `void *` one, or the walk sees no call of it. A call to a function the walk does not see defined, or
whose parameter's bytes the callee stores, returns or passes to a function pointer, is judged by its argument's
conversion, as a cast. The calls are joined by the functions' USRs over every unit, so a callee in another unit is
followed as one in the caller's is; a virtual call reads as each override the walk sees. A parameter the function
assigns or moves is read at any offset. A callee that reads back the type its callers pass, or a base of it, is no
finding, though the type's own members overlap, as a union's or a bit-field's do: only an overlap one side has and
the other does not is a pun.

A union's write of a constant whose bytes are all one, `0`, `0xFFFFFFFF`, `0x01010101`, a float's `0.0` or an
initializer of zeros, reads the same in either order: it is no access another member's accesses meet.

The manifest names what the port has laid out for the host:

```toml
[puns]
copies = ["copy4"]            # the game's copy helpers, by name: the destination first, the source second
host_order = ["ColorBytes"]   # the unions and structures the port declares in the host's order, by name
units = ["seam", "adapter", "importer"]  # the port's directories whose units are walked too: the default

[puns.macros]                 # the macros the port has made the host's, each with its reason
__HI = "fdlibm.h picks the high word by __LITTLE_ENDIAN, which sonar/legacy/libm.h defines on such a host"
```

A union `host_order` names, and a member whose type it names, is no `union` finding: the port has ordered it for the
host, as a shadowed header that declares a color's bytes `{b, g, r, a}` on a little-endian host does. A cast or copy
between such a type and its bytes in memory order still is. A finding whose text a macro of `[puns.macros]` spells,
in its definition, is none: the report counts them by macro.

Each finding is keyed by its function, its qualified name and parameters and, for a static function, its source; its
pattern; its types; and its ordinal among the findings of that key in the function, in the order of their places. No
line is in the key, so an edit that moves the code leaves the key as it was. The report, `sl_port/rewrite/puns.txt`,
lists each with its file and line, its unit and its function's address. The safe list holds an entry for each a
review read as safe:

```toml
[[safe]]
function = "Fade::render()"
pattern = "index"
types = "u8 from u32"
ordinal = [1, 2]
reason = "Both bytes are 0xFF or both 0: the word reads the same in either order."
```

`reason` is required. `ordinal` is 1 by default, or a list. The test fails on a finding no entry names, with the
entry it would take, and on an entry no finding matches: a fixed pun's entry leaves the list. A pun that changes a
value is fixed by a portability override that builds the console's value by value, `(u8)(word >> 24)` for its byte 0
and `a << 24 | r << 16 | g << 8 | b` for a word of its bytes.

What the check cannot see: a value that reaches another type through a variable of `void *` or a pointer stored and
read back, a parameter's bytes the callee stores or returns, which leaves its calls judged by their conversions, a
template's parameters and instantiations, whose definition's types are dependent, the port's units in other
directories than `[puns] units` names, and a pun only a run shows, as bytes the game's code fills at one type and
another reads at another.

## Inline assembly and paired singles

GameCube code uses PowerPC inline assembly and paired-single math, mostly in matrix libraries, fast copies and
decoders. Code that keeps a C branch for other compilers takes it, since `__MWERKS__` is not defined. Each other block
needs a C equivalent, written in the port's tree as an override.

`sonar/legacy/math.h` has the paired-single registers and instructions in C. Each function is one instruction, with
its operands in the assembly's order and the console's arithmetic, so a fallback reads line for line against the
assembly it replaces and keeps its register names:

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

`sl_ps_psq_l` and `sl_ps_psq_st` take a GQR's value and decode its quantization as the hardware does; `sl_ps_load` and
`sl_ps_store` are the loads and stores through `qr0`. The header also has the merges, the sign operations, the fused
lane operations, the sums and the estimates, and for integer code `sl_int_rotlw`, `sl_int_rlwinm` and the divides.
`sonar/legacy/fp.h` has the scalar instructions: `sl_fp_fctiw` and `sl_fp_fctiwz`, saturated as the hardware does, and
`sl_fp_fctiwz_i32`, the integer `fctiwz` gives, then
`sl_fp_stfiwx`, the single-precision arithmetic, and the double fused forms. sonarlib holds no copy of the console's
libraries; a port's fallbacks are its own.

## Floating-point determinism

Gameplay that must match the original to the bit, as replays and physics-driven events do, needs the console's
floating-point results. Operations on correctly rounded inputs give the same results on both; these are the places
that differ:

| Source | On the console | In a port |
|---|---|---|
| Fused multiply-add | The original compiler fused `a * b + c` in units built with contraction on. | `sonar::legacy` turns contraction off, and `__fmadds`, `__fmsubs`, `__fnmadds`, `__fnmsubs` and their double forms map to `sl_fp_madds` and its kin, inline, rounded once. A decompilation that spells each fused multiply-add as the intrinsic needs no edit; elsewhere, where the original fused and the result matters, a portability edit calls `sl_fp_madds` or `sl_fp_madd`; `p_UNIT_name_FP_CONTRACT` says which units fused. |
| Reciprocal estimates | `fres` and `frsqrte` return the hardware's table estimates. | `__fres` and `__frsqrte` map to `sl_fp_fres` and `sl_fp_frsqrte`, which give the hardware's bits. |
| Float to integer | `fctiwz` saturates; to an unsigned 32-bit integer, the compiler calls `__cvt_fp2unsigned`. | `sl_fp_fctiwz` saturates the same way, where an out-of-range cast in C is undefined; the convert pass wraps each conversion to unsigned in `__cvt_fp2unsigned`, and each other in `sl_fp_fctiwz_i32`, `fctiwz`'s integer ([The convert pass](#the-convert-pass)). |
| Single-precision multiply | A factor that holds an unrounded double is first rounded to 25 bits. | `sl_fp_muls` and its relatives do the same; the paired-single helpers use them. |
| Math library | The game links the decompilation's own math library (MSL). | `sonar/legacy/libm.h` renames the C library's math functions to `sl_legacy_` names, so the game's calls reach MSL's code, which the port compiles. `sl_port.py libm` fails on any call into the host's math library but `fma` and `fmaf`. |
| Denormals | A game may set the FPSCR's non-IEEE bit, which flushes them to zero. | Not reproduced: the helpers assume the bit is clear. |

The math library's own units define `SONAR_LEGACY_LIBM_UNIT`, so MSL's constants and classification macros take the
place of the host's. The Dolphin SDK kit's matrix library is the exception to the math rule
([The Dolphin SDK kit](#the-dolphin-sdk-kit)).

## CodeWarrior's runtime and static initializers

CodeWarrior's compiler called helpers from its runtime by name, and a decompilation calls them by hand: array
construction and destruction, the global destructor chain, a float conversion and a byte copy. `sonar::legacy` links
`sonar_legacy_runtime`, which defines them for the host with C linkage, so a port's game units reach them under the
names they already declare. They are the compiler's runtime, not sonarlib's API: they are not exported from a shared
`libsonar`, and the library stays static in every build. `sonar/legacy/runtime.h` declares them for a port's seams.

| Name | What it does on the host |
|---|---|
| `__construct_array`, `__destroy_arr` | Construct `n` elements first to last with `ctor(p, 1)` and destroy them last to first with `dtor(p, -1)`. A constructor that throws leaves the elements before it destroyed. |
| `__construct_new_array`, `__destroy_new_array` | The same, after the console's 16-byte header that holds the element size and count. The block is freed with the global `operator delete[]`, so a game that replaces it reaches its own. |
| `__register_global_object` | Adds an object and its destructor to a chain of the library's own. The game's 12-byte link storage is never written. The chain runs, last registered first, only when the port calls `sl_legacy_run_global_destructors()`, since a GameCube game's `main` never returns. |
| `__cvt_fp2unsigned` | The console's conversion of a double to an unsigned 32-bit integer: 0 below 0, `0xFFFFFFFF` from 2³² up and for a NaN. A unit must declare it on a double, as CodeWarrior's runtime defined it. The convert pass calls it where the console's compiler did ([The convert pass](#the-convert-pass)). |
| `__copy` | Copies bytes forward, one at a time, as an overlapping copy depends on. |

Sizes and counts are 32-bit, as the game passes them, and the float conversion takes a float, as the game declares
it. CodeWarrior's other helpers, such as `__div2i`, `__ptmf_*` and its exception tables, are added when a port calls
one.

A unit registers a static initializer as CodeWarrior did, with a pointer to its function in the `.ctors` section:

```c
__declspec(section ".ctors") static void *const __sinit_TItem_cpp_ref = (void *)__sinit_TItem_cpp;
```

`sonar/legacy/compiler.h` drops the section, so the overlay rewrites each such declaration, `static` or `extern`, in
the headers and in the units the port compiles; a unit it leaves out or replaces is not read. It removes the
`__declspec` and writes `SL_CW_CTOR(name)` after the semicolon, on the same line, so no line moves. `SL_CW_CTOR`
defines a constructor function that calls through the pointer. The host runs these before `main`, in link order, and
in each unit before the initializers its own compiler emits, as the console's `.ctors` table ran. A `.ctors`
declaration of another form, or any `.dtors` entry, fails the configure and names its file and line; such an entry is
the port's to handle in an override or a seam.

`sl_port.py census` compares the initializers. It reads the units the console's `.ctors` table ran from the
decompilation's splits, and lists each compiled unit with no host initializer as `uninitialized`. Such a unit is
either an entry the host never runs or a unit whose initializer the host's compiler folds into its data, such as a
table of pointers to members or a copy of a constant table, which CodeWarrior built at start; the port checks each
against the console's initializer. A unit with a host initializer that the console had not is listed as
`host-initialized`, a warning only, since the host's compiler may compute at start a value that CodeWarrior folded.

## Assets and the importer

A port ships no game data. The player brings their own disc, and the port's importer, a host program, converts its
files into a package once; the game then reads the package.

`sl-disc` checks and extracts a disc image:

```sh
sl-disc info game.iso
sl-disc verify game.iso --id GXXE01 --revision 0 --sha1 sys/main.dol=DIGEST
sl-disc extract game.iso disc
```

`verify` accepts several `--id` and `--revision` options and exits 1 when the image does not match. `extract` writes
`sys/` and `files/`, the layout Dolphin and decomp-toolkit read.

The importer links `sonar::import` (`sonar/import.h`, with the tools only). It begins an import with the disc (an image
or an extracted directory), the package to write, a cache directory and its own id and version, then adds one entry
per file of the package: its path, the byte ranges of disc files it reads, a named and versioned recipe, and a convert
function that writes its bytes. The import's descriptors have no size field.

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

Each entry's key covers the importer, the recipe and the input bytes, so a later run reuses what an earlier one made
and converts only what changed. The package is written whole, to a temporary file renamed over the old one, and the
same inputs give the same bytes in any order. `sl_import_abort` writes nothing.

A file the game reads as it is, such as a movie, is added with `sl_import_add_copy(imp, "movie/intro.sfd", &input)`
instead: the copy is read from the disc as the package is written, so it takes no cache space, and no convert or
recipe is named. Input paths, as `sl-disc verify`'s, find a system area as `sys/` and its file name, such as
`sys/main.dol`. Before it adds anything, an importer may look at its source: `sl_import_get_source_info` gives the
disc's id and revision, `sl_import_source_count` and `sl_import_source_file` list its files, `sl_import_source_find`
and `sl_import_source_read` find and read one, and `sl_import_verify` checks the SHA-1s of the files it expects,
reporting each that differs, so the importer can name the files of a disc that is not the one it supports.

A file of the disc that the importer does not put in the package is recorded with
`sl_import_leave(imp, "files/stage/boss.arc", SL_IMPORT_LEFT_PENDING, "the boss stage is not converted yet")`:
`SL_IMPORT_LEFT_PENDING` for one the port does not convert yet, `SL_IMPORT_LEFT_UNUSED` for one the port has no use
for, `SL_IMPORT_LEFT_DEFERRED` for one it does not convert yet that the game asks for ahead of its use, each with a
reason of up to 255 bytes. The path is the one the file would have in the package, and it is claimed
as an entry's is: adding it too, or leaving it twice, fails the import. The package keeps the records,
`sl_fs_left_out` answers from them for a path of the mount, and the SDK kit's DVD library reads them when the game
asks for a file the package lacks. A pending file stops the program with its path and the reason, because the game
cannot go on as it did on the console; an unused one is refused with one line in the log; a path no record names is
warned of once. A deferred file is refused with an error in the log and the game goes on: it is for a file the game
loads ahead of its use, such as a table every stage loads for a counter few runs visit, which as a pending file
would stop every run of a port that otherwise works. What uses it still fails, so the record's reason should say
what that is. An importer that records every file of the disc it does not add leaves no miss unexplained, and a
game that runs on without a file stops being a crash somewhere else.

A file whose structures point to one another, such as a model or a motion, is converted with `sl_schema_walk`
(`sonar/import_walk.h`). The importer gives it the file's bytes, the offsets its relocation table lists as slots, and
the root's offset and target. The schema's targets ([Pointer targets](file-formats.md#pointer-targets)), through the
visitors and type descriptions `sl-schema` writes for them, lead the walk from the root to every structure, array
and string, each laid out once however many pointers share it:

```c
#include "model.schema.h" /* sl-schema's, which includes sonar/import_walk.h */

static int convert_model(const uint8_t* bytes, size_t size, const uint32_t* slots, size_t slot_count) {
    sl_schema_target root = {0};
    root.kind = SL_SCHEMA_TARGET_STRUCT;
    root.type = &game_Model_type;
    root.count.value = 1;
    sl_schema_walk_desc desc = {0};
    desc.console = bytes;
    desc.console_size = size;
    desc.slots = slots; /* read from the file's relocation table, ascending */
    desc.slot_count = slot_count;
    desc.root_target = &root;
    desc.end_alignment = 32; /* the file's zero padding at its end */
    sl_schema_walk_out out;
    if (sl_schema_walk(&desc, &out) != SL_SCHEMA_WALK_OK)
        return 0; /* out.error_offset, out.error_type and out.error_field say where */
    /* write out.host_size bytes of out.host, and out.slots in the game's own table format */
    sl_schema_walk_free(&out);
    return 1;
}
```

The copy holds every object at its host size and alignment, in the console's order, each pointer an offset from the
copy's start, and `out.slots` lists those pointers for the game's loader to relocate. The walk fails, with the
check and the console offset, on what the schema does not account for: a slot no pointer reached, a pointer no slot
lists that is not 0, or bytes no object covers that are not zero padding at an alignment. A count the file does not
hold, such as one entry for each node of a model named elsewhere, comes from a count function the importer
registers for `[call NAME]`. `out.objects` lists each object of the copy, ascending, with its console and host
offsets and sizes and what its elements are. A target whose layout a format's own code knows, such as a list of
mixed words that a kit puts into the host's order, is declared as scalars of its alignment, found there by its
console offset, and converted again from its console bytes. The walk knows no game's table format: tested on
hand-built regions and on Phantasy Star Online's level table, text pairs and line groups.

A file may hold bytes its root does not reach: a model its authoring tool left in though nothing in the file points
to it. `sl_schema_walk` refuses such a file, since it cannot say what those bytes are. `sl_schema_walk_gaps` walks
it the same way and keeps each run of them, from the end of the reached object before it to the start of the one
after, as a gap: the copy holds a gap's bytes between the same two objects, as many as the file does, each set to a
fill byte the importer chooses, and none of its slots. It lists the gaps by console offset, size and offset in the
copy:

```c
sl_schema_walk_gap* gaps;
size_t gap_count;
if (sl_schema_walk_gaps(&desc, 0xDD, &out, &gaps, &gap_count) != SL_SCHEMA_WALK_OK)
    return 0;
/* write the copy as before, and gaps[i].host and gaps[i].size where the game's loader finds them */
sl_schema_walk_gaps_free(gaps, gap_count);
sl_schema_walk_free(&out);
```

What the root reaches is laid out and checked as in `sl_schema_walk`: every pointer of a reached object leads to a
reached object, so the game cannot follow one into a gap, and a slot the walk did not reach inside a reached object
still fails, with the object's type. What a gap guards against is the schema being wrong about where a reached array
ends: the bytes past it are fill, not the next object's, and a loader that knows the gaps can mark them (under
AddressSanitizer, `ASAN_POISON_MEMORY_REGION`) so that a read of one is a report. Before leaving bytes in gaps, an
importer should know them: which are pointed to only from other gaps, which by nothing. Such a walk refuses an
`[extent]` count (`SL_SCHEMA_WALK_GAP_EXTENT`), which would take a gap's bytes as elements up to the next reached
object: give the count by a member or a `[call NAME]` function. Tested on hand-built regions.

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

A package from another importer or version, a newer format, or a build with other pointer and `long` sizes or byte
order fails with `SL_ERROR_VERSION_MISMATCH`, so the player imports again. Each entry is checked against its hash when
it is first opened. The SDK kit's DVD library serves the mount as the disc: the game finds its files at their disc
paths, and its disk ID in `sys/boot.bin` when the package holds one. [Files and saves](files-and-saves.md) covers
mounts and [File formats](file-formats.md) the package.

`sl-package list PACKAGE [--provenance]`, `verify PACKAGE` and `extract PACKAGE DIRECTORY` inspect a package: its
importer and ABI, each entry's hash, size and path, and with `--provenance` the disc, the paths the importer left out
with their reasons and the ranges each entry came from.

`sl-card` moves saves between a port's save store and Dolphin's memory card files: `cards`, `files`, `new`, `import`,
`add`, `export`, `extract` and `remove`, on the store a port names with `--app` and `--org`, `--user-dir` or `--saves`.
Quit the game first, since a running port holds its cards.

## Modules and the host allocator

A port links the game's relocatable modules (RELs) into its executable and runs each module's set-up where the
original loaded it: the SDK kit's `OSLink` links nothing and returns `FALSE`.

A port may replace the global `operator new` with its game's. That operator then serves every C++ library in the
process too, such as a GPU driver's shader compiler. sonarlib opens a host scope on the calling thread around calls
that may reach such code, every call into the render module among them, and the port's `operator new` sends what a
thread asks for inside one to the host's allocator: `sl_mem_is_in_host_scope` says whether it is inside one. Glue that
calls platform code itself can open one with `sl_mem_host_scope_begin` and `sl_mem_host_scope_end` (`sonar/alloc.h`).

## The seam audit

`sl-seam-audit` checks that every file of the port that names a console API is accounted for. It reads the port's
`compile_commands.json`, scans each translation unit under the root and each source file it includes, and compares
what it finds with the port's policy:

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

A category gives its name prefixes and its headers, blank-separated; a header that ends in `/` takes a folder. A name
is a prefix followed by an upper-case letter or a digit, and a call is a name followed by `(`. Each file entry gives a
path from the root (a folder when it ends in `/`, the longest match deciding), its category, its kind and a note.
Comments and string literals are skipped and nothing is preprocessed. A source file that a unit includes in quotes,
such as a `.c` or `.inc` file, is scanned as a file of its own; headers are not scanned. Unknown keys are errors.

| Kind | A file that |
|---|---|
| `transitional` | Still calls the category's API, until its seam is written; its calls are counted |
| `list` | Builds display lists that a kit decodes |
| `reference` | Is built only into a reference program, which a test draws the original through |
| `types` | Names the category's types or data, or includes its headers, and calls nothing |
| `unsupported` | Is built but never run |
| `sdk` | Is one of the SDK's own units |
| `glue` | Is the port's |

The audit prints `unlisted path:line name` for a file the policy does not list, `called path:line name` for a call in
a `types` file, and `stale name path` for an entry no file uses, `sdk` and `glue` entries aside. Each category then
gets one line of counts:

```text
seam GX transitional 2 calls 14 list 1 reference 0 types 5 unsupported 0 sdk 12 glue 3 unlisted 0 called 0 stale 0 skipped 0
```

`skipped` counts the units outside the root. The audit exits 0 when nothing is unlisted, called or stale, 1 otherwise,
and 2 on bad arguments or an input it cannot read.

## Goldens, measured runs and profile-guided builds

A port tests itself with sonarlib's development API, outside the version promise: golden images of its frames
(`sonar/dev/goldens.h`), measured runs (`sonar/dev/measure.h`), and state dumps and replays.
[Testing a port](testing.md) describes them. A port's release can be a profile-guided build, trained on runs the port
adds with `sonar_profile_training` or puts in the training with `sonar_profile_train_with`
([Profile-guided builds](building.md#profile-guided-builds)).
