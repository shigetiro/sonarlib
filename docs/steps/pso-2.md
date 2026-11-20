# Step 2: The host's headers

After this step, every unit the port compiles finds its headers on a 64-bit host, and finds the host's where the
decompilation has stand-ins for the console's. The step proves it by preprocessing, not by compiling: making every
unit compile is step 7, and the console's math is step 3.

It has four parts:

- upstream, pso-decomp's stand-in C library headers move into a folder of their own, `include/clib`, keeping the
  match;
- in sonarlib, CodeWarrior's extensions and intrinsics in a generic header, forced into each unit with the
  exact-sim flags by one target, `sonar::legacy`, which Animal Crossing's port also takes at M7's step 1e;
- in `sl_port.py`, the stand-ins named in a port's manifest and a command that proves no unit reaches them;
- in Project OSP, the type headers shadowed onto `sonar/legacy_types.h`, its include roots and the units it leaves
  out until later steps, and a target that holds the game's units.

## Upstream

pso-decomp's `include/` held five stand-ins for the C library: `stdarg.h`, `stddef.h`, `stdio.h`, `stdlib.h` and
`string.h`. With `include` as an include root, they hide the host's headers of the same names from every unit.

The change moves them into `include/clib` and adds `-i include/clib` after `-i include` in `configure.py`. The game's
code includes them by the same names as before. Built from a clean tree, all 2,449 objects and the DOL are the same
bytes as before the change. Until pso-decomp takes it, the change is a commit on the branch `osp` in Project OSP's
`decomp/`, which `port.toml` follows (`remote = "."`, `branch = "osp"`), and `./osp update` moves the pin to it. Once
pso-decomp has it, `port.toml` follows `origin` and `master` again.

The SDK's stand-ins stay where they are, in `libs/dolphin/include/libc`, which the port does not use as a root. Its
`math.h` is the console's math, not a stand-in, and stays for step 3.

## sonarlib

### `sonar/legacy_compiler.h`

A header in `src/base/include/sonar`, beside `legacy_types.h` and `legacy_fp.h`, for any port of code that
CodeWarrior compiled. GCC and Clang only: on another compiler it stops with `#error`, until MSVC is supported. It
includes `sonar/legacy_fp.h` and defines:

| CodeWarrior's | The host's |
|---|---|
| `__declspec(section "...")` | Nothing. The host places the data. |
| `__declspec(weak)` | `__attribute__((weak))` |
| `__declspec` of anything else | A compile error that names it |
| `__abs(x)` | `sl_cw_abs(x)`: two's complement, so `__abs(INT_MIN)` is `INT_MIN`, as on the console |
| `__fabs(x)` | `sl_fp_fabs(x)` |
| `__fabsf(x)` | `__builtin_fabsf(x)` |
| `__frsqrte(x)` | `sl_fp_frsqrte(x)` |
| `__fres(x)` | `((float)sl_fp_fres(x))` |
| `__cntlzw(x)` | `sl_cw_cntlzw(x)`: the leading zeros of a 32-bit value, 32 for zero |
| `__lhbrx(base, offset)` | `sl_cw_lhbrx(base, offset)`: the 16-bit value at `base + offset`, its bytes reversed from the host's order |
| `__memcpy(d, s, n)` | `__builtin_memcpy(d, s, n)` |
| `__dcbt(base, offset)` | Nothing; both are evaluated. A cache hint. |
| `__sync()` | `__atomic_thread_fence(__ATOMIC_SEQ_CST)` |
| `__alloca(n)` | `__builtin_alloca(n)` |

`__declspec` works by token pasting, so a section's name is dropped whatever it is:

```c
#define __declspec(spec) SL_CW_DECLSPEC_##spec)
#define SL_CW_DECLSPEC_section SL_CW_IGNORE(
#define SL_CW_DECLSPEC_weak __attribute__((weak)) SL_CW_IGNORE(
#define SL_CW_IGNORE(...)
```

`__lhbrx` keeps what the instruction means in the code that uses it, a swap of the bytes of a value in memory. On the
console that memory is big-endian and the instruction reads it little-endian. On the host it reads the value and
swaps it. Code that uses `__lhbrx` to read data in the console's order needs a Portability edit instead.

The header does not define `__MWERKS__`, so code that tests it takes its other branch. Its helpers are `static inline`,
valid C11 and C++20, and return what CodeWarrior's intrinsics return:

```c
/* |x| in two's complement: INT_MIN gives INT_MIN. */
static inline int sl_cw_abs(int x);
/* The number of leading zero bits of x, 0 to 32. */
static inline int sl_cw_cntlzw(unsigned int x);
/* The 16 bits at (const char *)base + offset, any alignment, their bytes reversed from the host's order,
   zero-extended. */
static inline int sl_cw_lhbrx(const void *base, int offset);
```

### `sonar::legacy`

An `INTERFACE` target, `sonar_legacy` in `src/base/CMakeLists.txt`, with the alias `sonar::legacy`. On MSVC it is
empty until MSVC is supported. It is installed
and exported with the others, as `legacy`. A target that holds a port's game units links it, and gets:

- `sonar::base`, for the helpers in `legacy_fp.h`;
- C11 and C++20, as compile features. The compiler's extensions are the linking target's to set, since an interface
  target cannot: CMake's default, on, gives them;
- `sonar/legacy_compiler.h`, included before each C and C++ source with `-include`;
- the exact-sim flags ([porting-model.md](../porting-model.md), Types and compiler rules), as Animal Crossing's port
  sets them today:
  - `-fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks -ffp-contract=off`;
  - `-Werror=int-to-pointer-cast`, and for C `-Werror=pointer-to-int-cast`;
  - `-Werror=return-type`;
  - for C++, `-Wno-narrowing`, and on GCC `-fno-devirtualize-speculatively`.

Animal Crossing's port moves from its own `adapter/intrinsics.h` and flags to this target at M7's step 1e.

### `sl_port.py`

- **`[decomp] stand_ins`** in `port.toml`: the decompilation's files and folders that stand in for the host's
  headers, which no unit the port compiles may include. `check` fails when one of them does not exist at the pin.
- **`headers --out <dir> <compile_commands.json>`**, a new command. `--out` is the folder `configure` wrote, as
  `SonarPort.cmake` passes it. For each unit the port compiles, it takes the command whose file is the unit's
  source, or its overlay in `<dir>/tree` where it has one. It runs the command in its directory with the output,
  dependency-file and compile options replaced by `-E -H -o /dev/null`, so it only preprocesses and lists the headers
  it opens, one unit for each of the host's processors at a time. It fails when:
  - a unit does not preprocess. It prints the compiler's error;
  - a unit has no command in the file;
  - a unit opens a header under a stand-in. It names the unit, the stand-in and the chain of includes that reached it.

  When all pass, it prints the units and the headers they opened, in the decompilation and in the port.
- **`update` on a branch of the decompilation itself.** A port can follow a branch of `decomp/` itself, with
  `remote = "."` in `port.toml`. A commit on that branch, checked out, moves the decompilation off the pin, and `check`,
  which `update` runs first, then fails. So when that branch is checked out, has moved off the pin and no file is
  modified, `update` checks out the pin and configures it, plans from it as before, and returns to the branch whether
  the pin moves or not. When it moves, the decompilation ends on the branch at the new pin.

Its files:

- `tools/port/slport/manifest.py`: `stand_ins` in the schema and in `Manifest`;
- `tools/port/slport/port.py`: `check` proves each stand-in exists;
- `tools/port/slport/headers.py`, new: the command's work;
- `tools/port/sl_port.py`: the command;
- `tools/port/slport/update.py` and `tools/port/slport/decomp.py`: `update` on a branch of the decompilation itself.

### sonarlib's other files

- `src/base/CMakeLists.txt`: `sonar_legacy`.
- `cmake/SonarDecomp.cmake`: `sonar_decomp_add_units` turns CMake's scan for C++20 modules off for each unit it
  adds, as decompiled code has none. With C++20 and Ninja, CMake scans each C++ source before compiling it and gives
  its command `-fmodules-ts` and `-fdeps-format`, which make a preprocessing pass fail and cost every unit a second
  pass.
- `cmake/SonarInstall.cmake`: `sonar_legacy` installed and exported.
- `tests/CMakeLists.txt`, and the tests below.

## Project OSP

### `port.toml`

- **Include roots:** `libs/dolphin/include/dolphin` is dropped. Its empty `string.h` hides the host's from any unit
  that has the folder as a root, and the game's code reaches the folder only for `types.h`, which `include` has
  first. The roots are `build/GPOE8P/include`, `include`, `src` and `libs/dolphin/include`.
- **Configure:** `ninja pre-compile` after the decompilation's own configure. It writes the files under
  `build/GPOE8P/include/orig_asm` from the disassembly, which 12 of the game's units include as the bodies of their
  functions in assembly, so those units preprocess. Step 6 gives those functions C.
- **Stand-ins:** `include/clib`; `ctype.h`, `stdarg.h`, `stddef.h`, `stdio.h` and `string.h` in
  `libs/dolphin/include/libc`; and `libs/PowerPC_EABI_Support/include`, MSL's headers.
- **Left out** until the step that compiles them:
  - the SDK, 89 units in 18 modules (`psov3/ai/*` to `psov3/vi/*`), until step 6;
  - `psov3/PowerPC_EABI_Support/*`, MSL and the runtime. MSL's math units come back in step 3;
  - `psov3/TRK_MINNOW_DOLPHIN/*`, the debugger's stub, which the port never needs. Its two units with no source are
    among them.
- **Replaced:** none yet.

The game's 2,277 units, CRI's, Ginja's, the card file system's and MusyX's among them, are the units this step
preprocesses.

### Shadowed headers

Both of kind `portability`, each a copy of the original with these changes:

- **`include/types.h`:**
  - the integer and float typedefs come from `sonar/legacy_types.h`, so `u32` is 32 bits on every host;
  - `size_t` and `NULL` from the host's `<stddef.h>`;
  - `BOOL`, `TRUE`, `FALSE` and `ATTRIBUTE_ALIGN` as they are;
  - `nullptr` and `override` only for C, since C++20 has them;
  - `AT_ADDRESS(addr)` and `__REGISTER` empty: the host places data where it likes, and C++17 removed `register`;
  - `DECL_WEAK` as it is, which `legacy_compiler.h` makes the host's `weak`.
- **`include/dolphin/types.h`:** it shadows the SDK's `libs/dolphin/include/dolphin/types.h`.
  - Its typedefs come from `<types.h>`, the shadow above, so both headers give the same types.
  - `Ptr` and `uint` as they are. `uintptr_t` comes from the host's `<stdint.h>`, so it holds a pointer, and
    `INT_MIN` and `INT_MAX` from `<limits.h>`.
  - The host's `<ctype.h>`, `<stdarg.h>`, `<stdio.h>` and `<string.h>` in place of the SDK's stand-ins.
  - `<libc/math.h>`, the SDK's own, as before.

The SDK's headers include `"types.h"` from their own folder. The overlay gives them the shadow, as it does for any
quoted include of a shadowed header.

### `CMakeLists.txt`

- **`osp_game`:** an `OBJECT` library, left out of the default build, holding `${OSP_PORT_UNITS}` through
  `sonar_decomp_add_units(osp_game PREFIX OSP ROOT ... UNITS ...)`. Its include directories are
  `${OSP_PORT_INCLUDE_DIRS}`, and it links `sonar::legacy`.
- **`osp_headers`:** a test that runs `sl_port.py headers --out <build>/sl_port <build>/compile_commands.json`.
- **The pin** moves to the sonarlib commit that has the pieces above.

`CMakePresets.json`'s preset sets `CMAKE_EXPORT_COMPILE_COMMANDS`. `port.lock` gains the two headers' bases, written by
`./osp shadow`. `./osp` gains no command: `./osp test` runs `osp_headers` with the other tests.

## Tests

- **`base_legacy_compiler`** (tier unit), in `tests/unit/base/legacy_compiler_test.cpp` and `legacy_compiler_c.c`,
  linking `sonar::legacy`, on GCC and Clang:
  - `__cntlzw` of 0, 1, `0x80000000` and `0x00010000`: 32, 31, 0 and 15;
  - `__lhbrx` reverses a value's bytes, at an offset and unaligned;
  - `__fabs(-0.0)` is `+0.0`, and a NaN keeps its payload;
  - `__frsqrte` and `__fres` give `sl_fp_frsqrte`'s and `sl_fp_fres`'s results, `__fres` as a `float`;
  - `__abs` of -5, 0 and `INT_MIN`;
  - `__memcpy`, `__dcbt`, `__alloca` and `__sync` compile and do what they say, in C and C++;
  - data declared with `__declspec(section ".data")` and `__declspec(section ".sdata2")` keeps its value;
  - a function declared `__declspec(weak)` in the C file is replaced by a strong definition in the C++ file.
- **`tools_port`**, class `Headers` in `tests/unit/port/test_sl_port.py`: a port whose units all pass; a missing
  header; a stand-in reached through a chain of two headers, with the chain in the message; a unit with no command; a
  stand-in that does not exist, which `check` rejects.
- **`tools_port`**, class `Update`: with the manifest following a branch of `decomp/` itself, a commit on it moves the
  pin and leaves `decomp/` on the branch; a conflict changes nothing and leaves `decomp/` on the branch at its commit.

## Proof

- pso-decomp, built clean before and after the upstream change: every object and the DOL the same bytes.
- `base_legacy_compiler` and `tools_port` pass on sonarlib's `dev` preset.
- In Project OSP's checkout, with the change committed on `osp` in `decomp/`, `./osp update` moves the pin to it, and
  `./osp test` passes `osp_check`, `osp_status` and `osp_headers`. A fresh clone does the same once pso-decomp has the
  change.
- `./osp status` counts the units compiled, replaced and left out, and the two shadowed headers.
- Reported, not gated: how many of `osp_game`'s units compile already, from
  `cmake --build --preset default --target osp_game -- -k 0`, as the measure that step 7 starts from.
- **As built** (2026-11-20, the reference host):
  - pso-decomp, built clean at its master, 49b48c32e, and at the change, c727bffe2 on `osp` in Project OSP's
    `decomp/`, in a worktree of that `decomp/`: its 2,449 compiled objects, its 2,449 split objects and the DOL the
    same bytes (the DOL's SHA-256 `1f80fb82…`).
  - sonarlib's `dev` preset: 98 of 98 tests pass at 6d67112, `base_legacy_compiler` and `tools_port` among them;
    `ci-clang` is clean at 7a4a525, the last commit to change C or C++.
  - Project OSP at 6e77a8e, its pin at c727bffe2: `./osp test` passes `osp_check`, `osp_status` and `osp_headers`.
    The game's 2,277 units preprocess, none reaching a stand-in, and open 2,800 of the decompilation's headers and 7
    of the port's. In a clone of the port, a further commit on `osp` made `check` fail, and `./osp update` moved the
    pin to it, left `decomp/` on `osp`, and `check` passed.
  - `./osp status`: 2,449 units, all matched; 2,277 compiled, none replaced, 172 left out; two headers shadowed,
    both for portability.
  - `osp_game`: 198 of the 2,277 units compile. The others give 67,762 errors: about 43,666 from size asserts, about
    21,000 casts between pointers and 32-bit integers, 1,044 calls with no matching overload, 374 conflicting C
    declarations and 311 functions that must return a value. Step 4 takes most of them.
  - A fresh clone is not proven: c727bffe2 is only in the checkout's `decomp/` until pso-decomp takes it.
  - Choices the spec left open:
    - `check` reads each stand-in from git at the pin, and a stand-in the port shadows still counts as one;
    - `headers` reports each unit that reaches a stand-in once for each stand-in, with the chain of includes, and
      every failure in one message, then a summary of the counts; it does not run `check` first;
    - a unit's command is the one in the port's overlay when it has one, else the decompilation's; the check drops
      `-c`, `-MD`, `-MMD` and the separate forms of `-o`, `-MF`, `-MT` and `-MQ`, adds `-E -H`, and filters the
      compiler's `-H` output;
    - the units run in a pool as wide as the host's CPUs, and the tests compile with `cc`;
    - sonarlib's own headers count as neither the port's nor the decompilation's, unless the port is inside
      sonarlib's tree;
    - the `osp` script records the sonarlib it configured with and configures again when that changes;
    - the change upstream waits on `osp` in the port's `decomp/`, followed with `remote = "."`, and `update` plans
      from the pin when a commit on that branch has moved `decomp/` off it (1b1afab, 6d67112).

## What it leaves out

- The console's math: MSL's math units, and the SDK's `math.h` beside the host's (step 3).
- The changes upstream that make the game's code 64-bit (steps 4, 5 and 8), and the SDK (step 6).
- Compiling and linking every unit (step 7), with what it brings:
  - the `.ctors` tables that 22 units declare with `__declspec(section ".ctors")`, which the host does not run;
  - weak definitions at link;
  - CodeWarrior's `asm` functions;
  - the warnings that compiling finds the target should turn off.
- A fresh clone of Project OSP until pso-decomp takes the change: its commit is only in the checkout's `decomp/`.
- MSVC, and Windows hosts.
- CodeWarrior's other intrinsics, until a game uses them.
- Animal Crossing's port on `sonar::legacy` (M7's step 1e).

## Documents

- [porting-model.md](../porting-model.md):
  - Types and compiler rules: `sonar/legacy_compiler.h` and `sonar::legacy`;
  - Floating-point determinism: the intrinsics header is sonarlib's;
  - Where a port lives: `stand_ins`, `headers`, and `update` on a branch of the decompilation itself.
- [architecture.md](../architecture.md): `sonar::legacy` among the targets a port links.
- [roadmap.md](../roadmap.md): step 2's row.
- Project OSP's `docs/architecture.md`: the rule on sonarlib's headers allows the shadowed types and the forced
  header; 64-bit and the host names the pieces.
- Project OSP's `README.md`: what the build checks.
