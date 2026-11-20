# Step 3: The console's math

After this step, the port computes the game's math with the game's own math library, MSL's, as the console did,
and never with the host's. On the host, the game's calls to `sin`, `sqrtf` or `floor` and MSL's definitions of them
take names of their own, `sl_legacy_sin` and the like, so neither reaches the host's math library and the compiler
folds none of them with its own. A check of the objects proves no game object calls the host's.

It has four parts:

- upstream, MSL's float constants declared as `unsigned int`, which keeps the match and makes them as wide on the
  host as on the console;
- in sonarlib, a generic header, `sonar/legacy_libm.h`, forced into each unit by `sonar::legacy` after
  `legacy_compiler.h`, which Animal Crossing's port also takes at M7's step 1e;
- in `sl_port.py`, exceptions in a manifest's `leave_out` and `stand_ins`, and a command that checks objects for
  calls to the host's math library;
- in Project OSP, MSL's math units back from `leave_out` and built by default, the SDK's `math.h` shadowed for the
  host, and tests of both.

## Upstream

MSL keeps its float constants, `__float_nan`, `__float_huge`, `__double_max`, `__double_huge`, `__extended_min` and
`__extended_max`, as arrays of `unsigned long`, the console's 32-bit word, in `MSL_Common/Src/float.c`. Its
`__fpclassifyf` in `MSL_Common/float.h` reads a float's bits through an `unsigned long`. On a 64-bit host `long` is 64
bits: each constant takes 8 bytes, and `__fpclassifyf` reads 8 bytes from a 4-byte float.

The change declares them `unsigned int`, which is 32 bits on CodeWarrior and on every host the port supports:

- the six arrays in `MSL_Common/Src/float.c`;
- their declarations in `MSL_Common/float.h`, `MSL_Common_Embedded/Math/fdlibm.h`, `MSL_Common/Src/strtoul.c` and
  `MSL_Common/Src/ansi_fp.c`, so every declaration agrees with the definition;
- the local in `__fpclassifyf`.

The names are C's, so no symbol changes. Built from a clean tree, all 2,449 objects and the DOL are the same bytes as
before. The change is a second commit on `osp` in Project OSP's `decomp/`, after step 2's, and goes upstream with it
([step 2](pso-2.md#upstream)).

## sonarlib

### `sonar/legacy_libm.h`

In `src/base/include/sonar/`. It is for a port's game units only: anything that includes it calls the console's math
library, which the port must compile.

- **The host's math headers first.** It includes `<math.h>`, and `<cmath>` in C++, so the host's declarations keep
  the host's names before the renames below. A host header that calls the math library by name, included after it,
  takes the renames: game units include no such header.
- **Byte order.** It stops with `#error` on a big-endian host. fdlibm picks its word order with `#ifdef
  __LITTLE_ENDIAN`, which glibc defines and other C libraries do not, so it defines `__LITTLE_ENDIAN` as 1234 when the
  host has not.
- **The renames.** `#define X sl_legacy_X`, for:
  - C89's 22 functions: `acos`, `asin`, `atan`, `atan2`, `ceil`, `cos`, `cosh`, `exp`, `fabs`, `floor`, `fmod`,
    `frexp`, `ldexp`, `log`, `log10`, `modf`, `pow`, `sin`, `sinh`, `sqrt`, `tan` and `tanh`;
  - their 22 float forms, `acosf` to `tanhf`;
  - `copysign`, `nextafter` and `scalbn`, and their float forms;
  - `__fpclassifyf` and `__fpclassifyd`, which glibc also declares;
  - fdlibm's internals: `__ieee754_*` and `__kernel_*` for each function fdlibm declares.

  A macro, not an assembler label, renames them: the compiler knows `sin` as a builtin and folds `sin(1.0)` with its
  own correctly rounded result, and `sl_legacy_sin` it does not know.
- **Prototypes.** It declares each renamed function with its standard prototype and C linkage, so a game's own
  declaration that disagrees fails to compile instead of passing a float where the definition reads a double. It
  leaves out the ones the console's headers define inline or declare otherwise: `sqrt`, which the SDK declares on
  `float`; `sqrtf` and `fmodf`, which the SDK defines inline; and `__fpclassifyf` and `__fpclassifyd`, which MSL
  defines inline and the SDK declares returning `long`.
- **In the math library's own units**, those that define `SONAR_LEGACY_LIBM_UNIT`:
  - it undefines the host's `__P`, `NAN`, `INFINITY`, `HUGE_VALF`, `FP_NAN`, `FP_INFINITE`, `FP_ZERO`, `FP_NORMAL`,
    `FP_SUBNORMAL`, `fpclassify`, `signbit`, `isfinite`, `isnan` and `isinf`, so MSL's own definitions take their
    place. MSL's `NAN` is the console's NaN, `0x7FFFFFFF`, where the host's is `0x7FC00000`;
  - MSL defines `fabs`, `sqrt`, `__fpclassifyf` and `__fpclassifyd` inline in its headers or in several units. It
    declares each without `inline` and marks it `#pragma weak`, before MSL's definitions, so each unit emits one
    weak definition and the link keeps one.

### `sonar::legacy`

It forces `sonar/legacy_libm.h` after `sonar/legacy_compiler.h`, with `-include`.

### `sl_port.py`

- **Exceptions.** An entry of `[units] leave_out` or `[decomp] stand_ins` that starts with `!` takes back what an
  earlier entry took, as in a `.gitignore`: the last entry that takes a unit or a header decides.
  - In `leave_out`, `!<pattern>` keeps the units it takes, which an earlier pattern left out. Each pattern, with or
    without `!`, must take at least one unit, and a `!` pattern must take one an earlier pattern left out.
  - In `stand_ins`, `!<path>` is a file or folder under an earlier stand-in, which units may reach. `check` proves it
    exists at the pin and lies under a stand-in. `headers` passes a header under it.
- **`libm [--nm <nm>] <object>...`**, a new command. It lists each object's undefined symbols with `nm` (default
  `nm`) and fails when one is a function of the host's math library: those of C17's `<math.h>`, in their double,
  float and `long double` forms, and the helpers glibc's classification macros call (`__fpclassify`, `__isnan`,
  `__isinf`, `__finite`, `__signbit` and their float forms). `fma` and `fmaf` pass: they are `SL_FMADD`'s, the one
  fused operation the rules allow ([porting-model.md](../porting-model.md), Floating-point determinism). It names each
  object and symbol that fails, and prints how many objects it checked.

Its files: `tools/port/slport/manifest.py` and `overlay.py` for `leave_out`; `port.py` and `headers.py` for
`stand_ins`; `tools/port/slport/libm.py`, new; `tools/port/sl_port.py`.

### sonarlib's other files

- `src/base/CMakeLists.txt`: the forced header.
- `cmake/SonarInstall.cmake`, if the header needs installing beyond `base`'s include folder.
- `tests/CMakeLists.txt`, and the tests below.

## Project OSP

### `port.toml`

- **`leave_out`** keeps MSL's math, 28 units, after `"psov3/PowerPC_EABI_Support/*"`:
  - `"!psov3/PowerPC_EABI_Support/MSL/MSL_C/MSL_Common_Embedded/Math/*"`, fdlibm's 26;
  - `"!psov3/PowerPC_EABI_Support/MSL/MSL_C/PPC_EABI/Src/math_ppc"`, the float forms;
  - `"!psov3/PowerPC_EABI_Support/MSL/MSL_C/MSL_Common/Src/float"`, the float constants.
- **`stand_ins`** lets MSL's units reach their own math headers, after `"libs/PowerPC_EABI_Support/include"`:
  `"!libs/PowerPC_EABI_Support/include/MSL_C/MSL_Common_Embedded/Math/fdlibm.h"` and
  `"!libs/PowerPC_EABI_Support/include/MSL_C/MSL_Common/float.h"`.

### The shadowed `libc/math.h`

Of kind `portability`, `include/libc/math.h`, a copy of the SDK's `libs/dolphin/include/libc/math.h` with these
changes:

- It undefines the host's `NAN`, `HUGE_VALF`, `INFINITY`, `FP_NAN` to `FP_SUBNORMAL`, `fpclassify` and `isfinite`, and
  `fabs` and `fabsf`, before its own definitions of them.
- In C++, its declarations without bodies are in `extern "C"`. On the console `#pragma cplusplus on` gave every
  function after it C++ linkage, but the game's objects call each of them by its C name.
- Its inline `sqrtf`, `sqrt` and `fmodf` are C++ `inline` in C++, and `static inline` in C. In C, CodeWarrior's
  `extern inline` would define each in every unit.
- `__fpclassifyf` and `__fpclassifyd` return `int`, as MSL defines them. `long` is wider on the host.
- `#pragma cplusplus` goes, which the host's compilers do not know.

### `CMakeLists.txt`

- **`osp_libm`:** an `OBJECT` library in the default build, holding the units of `${OSP_PORT_UNITS}` under
  `psov3/PowerPC_EABI_Support/`, with `SONAR_LEGACY_LIBM_UNIT` defined, MSL's include folder
  `${OSP_DECOMP_ROOT}/libs/PowerPC_EABI_Support/include` after `${OSP_PORT_INCLUDE_DIRS}`, and `sonar::legacy`.
  `osp_game` holds the rest.
- **`osp_libm_check`:** a test that runs `sl_port.py libm` on `$<TARGET_OBJECTS:osp_libm>`.
- **`osp_math`:** a test program in `tests/math_test.cpp`, linking `osp_libm` and `sonar::legacy`, which includes the
  SDK's `<libc/math.h>` as the game's code does (below).
- **The pin** moves to the sonarlib commit that has the pieces above.

`port.lock` gains the shadow's base, written by `./osp shadow`. `./osp` gains no command.

## Tests

- **`base_legacy_libm`** (tier unit), in `tests/unit/base/legacy_libm_test.cpp` and `legacy_libm_c.c`, linking
  `sonar::legacy`, on GCC and Clang. The test defines the functions it calls, standing in for a port's MSL:
  - `sin(0.5)` calls the test's `sl_legacy_sin`, in C and C++, and `sin` from `<math.h>` included again after the
    header is still the rename;
  - `sqrt`, `sqrtf`, `fmodf`, `__fpclassifyf` and `__fpclassifyd` have no prototype from the header, which the test
    proves by declaring `float sqrt(float)` itself;
  - in a unit defining `SONAR_LEGACY_LIBM_UNIT`, `NAN` is undefined, and `fabs` defined inline in two units links as
    one weak definition.
- **`tools_port`**, in `tests/unit/port/test_sl_port.py`:
  - `leave_out` with a `!` pattern keeps the units it takes; a `!` pattern that takes no left-out unit fails;
  - a `!` stand-in passes `headers` for a header under it, and `check` rejects one that does not exist at the pin or
    lies under no stand-in;
  - `libm` passes an object that calls `fma` and a renamed `sl_legacy_sin`, and fails one that calls `sin`, `sqrtf` or
    `__fpclassifyf`, naming each.
- **`osp_math`**, in Project OSP:
  - exact results from the functions that only move bits: `floor`, `ceil`, `fabs`, `copysign`, `frexp`, `ldexp`,
    `modf`, `scalbn` and `nextafter`, which depend on fdlibm's word order;
  - `sin`, `cos`, `tan`, `atan`, `atan2`, `acos`, `asin`, `log` and `pow` within 2 units in the last place of the
    host's `long double` results at a few points each;
  - the float forms `sinf`, `cosf`, `tanf`, `powf` and `floorf`, and the SDK's inline `sqrtf` and `sqrt`;
  - `acos(2.0)` is MSL's NaN, the console's bits as a double, `0x7FFFFFFFE0000000`.

## Proof

- pso-decomp, built clean before and after the upstream change: every object and the DOL the same bytes.
- `base_legacy_libm`, `base_legacy_compiler` and `tools_port` pass on sonarlib's `dev` preset; `ci-clang` and
  `clang-format` are clean.
- In Project OSP's checkout, with the change committed on `osp` in `decomp/`, `./osp update` moves the pin to it, and
  `./osp test` passes `osp_check`, `osp_status`, `osp_headers`, `osp_libm_check` and `osp_math`.
- `./osp status` counts 2,305 units compiled and 144 left out, and three shadowed headers.
- Reported, not gated: how many of `osp_game`'s units compile, against step 2's 198.
- **As built** (2026-11-20, the reference host):
  - pso-decomp, built clean at c727bffe2 and at the change, ce8c46474 on `osp` in Project OSP's `decomp/`, in a
    worktree of that `decomp/`: its 2,449 objects and the DOL the same bytes (the DOL's SHA-256 `1f80fb82…`).
  - sonarlib's `dev` preset: 99 of 99 tests pass at 845a071, `base_legacy_libm`, `base_legacy_compiler` and
    `tools_port` among them; `ci-clang` builds 845a071 with no warnings and passes them; `clang-format` is clean.
  - Project OSP at fd49424, built against sonarlib's 845a071 through `SONARLIB_DIR`: `./osp update` moved the pin to
    ce8c46474 and its gate passed, and `./osp test` passes `osp_check`, `osp_status`, `osp_headers`, `osp_libm_check`
    and `osp_math`. `osp_headers`: the 2,305 units preprocess, none reaching a stand-in, and open 2,801 of the
    decompilation's headers and 8 of the port's. `osp_libm_check`: 28 objects, none calling the host's math library.
    Built with Clang, `osp_libm` and `osp_math` pass too.
  - `./osp status`: 2,449 units, all matched; 144 left out, so 2,305 compiled; none replaced; three headers shadowed,
    all for portability.
  - `osp_game`: 197 of its 2,277 units compile, one fewer than step 2's 198, with 67,789 errors. 22 units have 28
    errors on the math library's names, the declarations that disagree (What it leaves out), more than the spec named:
    - 14 of MusyX's, through `musyx_runtime_a.h`'s `powf` of three arguments;
    - seven of the game's, which declare `acos`, `asin`, `atan`, `pow` or `log` with no parameters or on `f32`:
      `text_803D8F74.cpp`, `TCameraCtrl_803D676C.cpp`, `TBoss5GryphonLightningWing_80324CEC.cpp`,
      `TDuelEffectString.cpp`, `TObjPlayer_80036824.cpp`, `TObjPlayer_80083594.cpp` and `TChCrLoadAfsTextureReq.cpp`;
    - `TObjPlayer_803DF7A8.cpp`, which defines a `static inline` `fabs` of its own, now the name of an external
      function. It has no other error: it is the unit lost.

    Step 4 was to fix all 22. It fixed three; its As built lists the rest.
  - Choices the spec left open:
    - `base_legacy_libm` has two more sources, `legacy_libm_msl_a.c` and `legacy_libm_msl_b.c`, which define `fabs`
      inline with `SONAR_LEGACY_LIBM_UNIT`, so the test proves the two definitions link as one function;
    - in the math library's units, `sonar/legacy_libm.h` silences Clang's `-Wstatic-in-inline`: MSL's `fabs` calls
      the static `__fabs`, and its definition is an external one, not an inline one;
    - `!` works in `[units] replace` too, as in `leave_out`;
    - `osp_math` checks no `scalbn`: neither MSL nor the DOL defines one, and none of the game's files calls it;
    - `osp_math` compares `pow(0.9, 100)` with `powl` of the double 0.9, not of `0.9L`: at the hundredth power the two
      differ by about 20 units in the last place;
    - Clang warns twice of a dangling `else`, in fdlibm's `e_log.c` and `s_ldexp.c`, sources the port does not edit;
    - the `osp` script configures again after a configure that failed, and stops when configuring for `sl_port`
      fails (7ef5fe3).
  - A fresh clone is not proven: ce8c46474 is only in the checkout's `decomp/` until pso-decomp takes it, and
    845a071 only in the developer's sonarlib until it is pushed. The fusion this step leaves out is still to do.

## What it leaves out

- **Fusion.** MSL's math was built with `-fp_contract on`: the console's objects hold 185 fused multiply-adds, 40 of
  them in `e_acos`, 30 in `e_asin` and 24 each in `k_rem_pio2` and `e_pow`. The port builds them without contraction,
  as the rules say, so a result can differ from the console's in its last bit until each site says `SL_FMADD`. That
  needs `SL_FMADD` itself and zkit's contraction audit, neither built yet, and covers the few game units built with
  `-fp_contract on` too. It is a step of its own, step 16, before step 17 compares replays.
- **Declarations that disagree.** Two of the game's units declare `acos` and `atan` on `f32` (`text_803D8F74.cpp`
  and `TCameraCtrl_803D676C.cpp`), and MusyX's `musyx_runtime_a.h` declares a `powf` of three arguments. With the
  prototypes they fail to compile, as they should; step 4 fixes them.
- MSL's other units, the runtime and the C library, which the host's replace (step 7).
- `long double`: CodeWarrior's is a double, the host's is not. No unit of MSL's math uses it.
- Animal Crossing's port on the header (M7's step 1e), whose `adapter/names.h` does the same today under `ac_` names.

## Documents

- [porting-model.md](../porting-model.md):
  - Floating-point determinism, the decompilation's math library: `sonar/legacy_libm.h` and `sl_port.py libm`;
  - Where a port lives: `!` in `leave_out` and `stand_ins`, and `libm`.
- [architecture.md](../architecture.md): `sonar::legacy` forces both headers.
- [roadmap.md](../roadmap.md): step 3's row, and the status line.
- Project OSP's `README.md`: what the build checks.
- Project OSP's `docs/architecture.md`: the console's math, if it names what the port compiles.
