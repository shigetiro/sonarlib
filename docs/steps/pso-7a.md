# Step 7a: The functions only in assembly

After this step, every function of Phantasy Star Online that exists only as CodeWarrior assembly has C that a 64-bit
host compiles. The C follows the assembly line for line, onto sonarlib's functions for the console's instructions, so
it computes the console's bits. The 13 units that hold the assembly compile in `osp_game`. It is the first of the
steps that make every unit compile and link ([their overview](pso-7a-to-7e.md)).

It has three parts:

- upstream, in pso-decomp:
  - the five words a unit boundary cut from `LaunchDol` folded back into it;
  - the game's function at 0x803E3110 given a name of its own in place of GX's `GXSetVtxAttrFmtv`;
  - C tried for three short functions;
  - the 13 units' other errors fixed where the match keeps;
- in sonarlib, `sonar::legacy` and the port tools:
  - the console's instructions the fallbacks need that `sonar/legacy_fp.h` and `sonar/legacy_math.h` lack;
  - `-Wno-changes-meaning`;
  - the override locator taking an `asm` function whole;
  - `sl_port.py census`;
- in Project OSP:
  - the C fallbacks as overrides of the portability kind;
  - `LaunchDol` reported unsupported;
  - a test that runs each fallback.

## The functions

The census of 2026-11-21, at `osp` 59ec9b76c: 32 functions and five words, 1,401 instructions, in 13 units. None of
them has C that matches. Two have a C version a host compiles, under `#else`, which was written by hand beside the
assembly and never proved.

| Unit | Functions, with their instructions | What they do |
|---|---|---|
| `musyx/runtime/Chorus/chorus_fx.c` | `do_src1` 102, `do_src2` 123 | MusyX's chorus: resampling the delay line |
| `musyx/runtime/StdReverb/reverb.c` | `DoCrossTalk` 100, `HandleReverb` 323 | MusyX's standard reverb |
| `pso/camera/TCameraCtrl_803D749C.cpp` | `convert_color_f32_to_u8` 10, `convert_color_u8_to_f32` 10 | colors between floats and bytes, through GQR1 |
| `pso/math/MatrixTransforms.cpp` | `subtract_vector` 9 | |
| `pso/math/MatrixVector.cpp` | `vector_length` 9, `matrix_identity` 11 | |
| `pso/player/TObjPlayer_803E1A58.cpp` | `translate_current_matrix_ps` 25, `TObjPlayer__sub_803E1CA4` 8, `rotate_current_matrix_x_ps` 22, `reorder_current_matrix_ps` 23, `push_reordered_matrix_ps` 6, `TObjPlayer__sub_803E1F60` 14, `push_identity_matrix_ps` 6 | the matrix stack, `current_matrix` |
| `pso/unk/text_803D647C.cpp` | `sin_table_lookup` 7, `cos_table_lookup` 7 | the sine and cosine table |
| `pso/unk/text_803D853C.cpp` | `vec3_add_to` 9, `vec3_dot` 10, `vec3_cross` 21 | |
| `pso/unk/text_803D9650.cpp` | `matrix_apply_translation` 22 | |
| `pso/unk/text_803D96A8.cpp` | `normalize_vector` 15, `transform_point_by_current_matrix` 24, `rotate_vector_by_current_matrix` 26, `rotate_matrix_by_node_angles` 77, `push_matrix` 19, `scale_current_matrix` 24, `post_translate_matrix` 24 | the matrix stack |
| `pso/unk/text_803E2F28.cpp` | `GXSetVtxAttrFmtv` 160, `transform_chunk_vertices_pos_normal` 72, each with C under `#else` | the chunk models' vertices, weighted and not |
| `pso/unk/text_8042E8C4.cpp` | `LaunchDol` 78 | starts another program from the disc |
| `pso/ui/frontend/TAdTrialModemChkGC_8042E9FC.cpp` | `pad_03_8042E9FC_text`, 5 words | `LaunchDol`'s restore and return |

What the assembly uses, by dtk's disassembly:

- **Paired singles**, 417 instructions in 18 functions: `psq_l`, `psq_lu`, `psq_st`, `psq_stu`, `ps_madds0`,
  `ps_madds1`, `ps_mul`, `ps_sum0`, `ps_merge00`, `ps_merge01`, `ps_merge11`, `ps_muls0`, `ps_muls1`, `ps_madd`,
  `ps_sub` and `ps_add`. Every load and store is through `qr0`, the SDK's unscaled float, except in three
  functions, which set GQR1 themselves and then use it:
  - the color converters set 0x08040804, `u8` with a scale of 8 both ways;
  - `GXSetVtxAttrFmtv` sets 0x08070807, `s16` with a scale of 8.
- **Floating point:** `lfs`, `stfs`, `lfd`, `fmuls`, `fmadds`, `fmsubs`, `fnmsubs`, `fadds`, `fsubs`, `fmr`,
  `fneg`, `fres` and `frsqrte`; the double `fmul` and `fmadd` in `vec3_cross` and `scale_current_matrix`; and
  `fctiw`, `fctiwz` and `stfiwx` in MusyX's four.
- **Integers:** branches and the count register (`bdnz`, `bdz`), `rlwinm`, `clrlslwi`, `slwi`, and in `do_src1`
  and `do_src2`, `addc` with `mcrxr`, a branch on the carry.
- **MusyX's conversion of an integer to a float**: the high word 0x43300000 and the integer with its sign bit
  flipped stored to the stack, loaded as one double by `lfd`, and the double 2^52 + 2^31 subtracted. Its results
  are saturated back to integers by `fctiwz`, or `fctiw` in `DoCrossTalk`, and stored by `stfiwx`.
- **Entries into other functions:**
  - `push_reordered_matrix_ps` and `push_identity_matrix_ps` end by branching into the middle of another function,
    at `reorder_matrix_ps_entry` in `reorder_current_matrix_ps` and at `identity_matrix_ps_entry` in
    `TObjPlayer__sub_803E1F60`;
  - `rotate_current_matrix_x_ps` calls `TObjPlayer__sub_803E1CA4`, which returns a sine and a cosine in `f1` and
    `f2`.

  Nothing outside the unit uses either entry.

## Upstream

Each change is a commit of its own on `osp`, made and proved as the overview says ([What is decided for
all five](pso-7a-to-7e.md#what-is-decided-for-all-five)).

### `LaunchDol` folded

The decomp contract's rule that every address has one home, and its units made from boundary evidence. The comment
on `pad_03_8042E9FC_text` already says what the five words are: `LaunchDol`'s epilogue, cut off by the boundary at
0x8042E9FC, after 20 versions of CodeWarrior were tried and none built them as a function of their own. The fold
follows the developer's own fold on pso-decomp (fd36aafb93):

- `symbols.txt`: `LaunchDol`'s size from 0x138 to 0x14C;
- `splits.txt`: `text_8042E8C4.cpp`'s `.text` ends at 0x8042EA10, and the next unit's starts there;
- the next unit is named by its new start, `TAdTrialModemChkGC_8042EA10`, in `splits.txt`, `linked_units.txt`,
  `configure.py` if it names it, and the file's own name, as the decomp contract's rule for a rename asks: every
  spelling at once;
- `pad_03_8042E9FC_text`, its `force_active` pragma and its comment removed from that unit; `LaunchDol`'s
  assembly, which upstream's `tools/orig_asm.py` writes from the symbol's size, takes the five words.

Neither unit has flags of its own in `configure.py`, so no flag moves. The units' count stays the same. The exact
functions fall by one, `pad_03_8042E9FC_text`, whose words `LaunchDol` now holds, and the matched bytes stay the
same.

### `GXSetVtxAttrFmtv` renamed

The function at 0x803E3110 transforms a chunk model's weighted vertices: it takes a job, a matrix and a flag to
accumulate, where GX's `GXSetVtxAttrFmtv` takes a vertex format and a list. A size matcher gave it the name. On a
host the SDK's GX defines that name: the glue at step 10, the stubs at 7e. So the game's function takes a
placeholder with its address, `sub_803E3110`, as step 6's seven did. The rename changes its definition under
`__MWERKS__`, its `#else` C, its one call, its assembly's file name and `symbols.txt`. A name from evidence may
replace the placeholder later.

### C tried for three

`vec3_dot`, `sin_table_lookup` and `cos_table_lookup` are short and may be compiler output. Each is tried as C in its
unit, by `zkit-recover-function`, with `zkit try`. One that matches replaces its assembly upstream, and the port
compiles it as it is. One that does not stays assembly, and gets a fallback below. The table functions use `r6` and
`r7` where CodeWarrior would use `r0` and `r4`, which suggests hand-written assembly. `TObjPlayer__sub_803E1CA4`
returns two registers, which C cannot, and is not tried.

### The 13 units' other errors

Fixed by the decomp contract's rules where the match keeps:

- `TCameraCtrl_803D749C.cpp`: `camera_motion_context_table` and `model_draw_context` defined with the linkage
  their owner's header declares them with; `select_motion_sampler`'s argument passed with its parameter's type,
  not cast from an integer;
- `TObjPlayer_803E1A58.cpp`: `current_matrix` declared once, as `GinjaTextureMatrices.h` declares it,
  `GinjaMatrix*`. The units that declare it again as `u8*`, `MatrixVector.cpp` and `TCameraCtrl_803D6538.cpp`,
  include the header instead, and the two casts of it to `void*` go;
- `text_803D853C.cpp`: `debug_font_texture_i4` defined with its header's linkage;
- `text_803D96A8.cpp`: `apply_quat_rotation` defined with its header's linkage;
- `text_803E2F28.cpp`: `set_chunk_alpha_compare_ref`, which returns nothing, declared `void`, its callers reading
  no result; and the function at line 924 given the return its other paths have, where the match keeps it.

An error that cannot be fixed with the match kept becomes an override in Project OSP, listed in the step's As built.
`TAdTrialModemChkGC`'s only error is the `asm` of `pad_03`, which the fold removes.

### As built

Done 2026-11-21, five commits on `osp`, 59ec9b76c..a7bfb4daf. Two parts were built otherwise than planned:

- **No fold.** The fold built the same DOL. But upstream's `tools/check_pr.py` counted `pad_03_8042E9FC_text`,
  whose words `LaunchDol` took, as an exact function lost, and it has no way to reconcile one. The developer's own
  folds on pso-decomp, bb6183fe4e and f7eeb0f26f, join units in `splits.txt` and absorb no function. So the fold was
  reverted, and `3c00e681c` builds `pad_03` only for CodeWarrior instead. Nothing reaches its words, so no other
  compiler needs them. `TAdTrialModemChkGC_8042E9FC` keeps its name, and on a host it compiles with no override.
- **A name, not a placeholder.** `sub_803E3110` added three address-named functions to `zkit quality`'s count. So
  `ab27dd9ee` names the function for what it does: `transform_chunk_vertices_weighted`.

None of the three tried as C matched, so each stays assembly, with a fallback:

- the table functions are hand-written: they load the table's address into `r6` and `r7` with `lis` and `addi`;
- `vec3_dot`'s closest try, with `fp_contract` off, had the assembly's instructions in other registers.

The units' other errors:

- `8179787cc`: five C++ names defined outside `extern "C"`, as their headers declare them:
  `camera_motion_context_table`, `default_model_draw_context`, `model_draw_context`, `debug_font_texture_i4` and
  `apply_quat_rotation`.
- `c6f2e6f0c`:
  - `bind_motion_channel_samplers` takes the `NJS_MOTION*` its callers pass, which changes its mangled name in
    `symbols.txt` and `config.yml`;
  - `set_chunk_alpha_compare_ref` returns `void`;
  - `TObjPlayer_803E1A58` declares `current_matrix` as `saddr`, not `GinjaMatrix*`. The global is defined `u32` in
    `RenderSbssGlobals.cpp` and declared in 17 other files, with seven types. `GinjaTextureMatrices.h`, the header
    that would type it, declares GX's and the matrices' functions in conflict with the SDK's. Declaring it once, in
    its owner's header, is 7b's work, and making it a pointer is 7c's.
- `a7bfb4daf`: `draw_chunk_vertices_cached` was a C function spelled as CodeWarrior's mangling of a `TObjPlayer`
  member. It is now defined as the static member its symbol names, which the override locator can find. Its path
  at line 924 that returns nothing could not take a return with the match kept. It is the one override that does
  not replace assembly.

Every object's bytes are the same as at 59ec9b76c but for two names: the function at 0x803E3110's, and
`bind_motion_channel_samplers`'s mangling.

## sonarlib

### `sonar/legacy_fp.h`

The console's instructions that move between floats and integers:

```c
/* fctiw and fctiwz: x converted to a 32-bit integer, rounded to nearest even or toward zero, and saturated as the
   hardware does: a NaN or a value below INT32_MIN gives 0x80000000, a value above INT32_MAX 0x7FFFFFFF. The result
   is the register the instruction writes, the integer in its low word and 0xFFF80000 in its high word, as a double,
   so a fallback keeps it in the register it names. */
static inline double sl_fp_fctiw(double x);
static inline double sl_fp_fctiwz(double x);

/* stfiwx: the low word of a register's image stored at p. */
static inline void sl_fp_stfiwx(void* p, double image);

/* lfd of a doubleword that a fallback holds as two words, the high one first as the console's memory has it. */
static inline double sl_fp_from_words(uint32_t hi, uint32_t lo);

/* fmadd, fmsub, fnmadd and fnmsub: the double fused forms, in the assembly's order, a * c + b rounded once. */
SL_API double sl_fp_madd(double a, double c, double b);
SL_API double sl_fp_msub(double a, double c, double b);
SL_API double sl_fp_nmadd(double a, double c, double b);
SL_API double sl_fp_nmsub(double a, double c, double b);
```

The fused forms follow the single forms' rule for a NaN: the first NaN operand quieted, in the order a, b, c.

### `sonar/legacy_math.h`

- `sl_ps_psq_l(const void* p, int w, uint32_t gqr)` and `sl_ps_psq_st(void* p, sl_ps v, int w, uint32_t gqr)`:
  `psq_l` and `psq_st` with a GQR's value, decoded as the hardware does. A load reads the load half's type (0
  float, 4 `u8`, 5 `u16`, 6 `s8`, 7 `s16`) and scale. A store reads the store half's. A float is `sl_ps_load`'s or
  `sl_ps_store`'s. An integer goes through `sl_ps_dequantize` or `sl_ps_quantize` with its type's range. `w` = 1
  moves one value and loads 1.0 into `ps1`. Integers are read and written in the host's byte order, as the
  importer leaves the game's data. A fallback keeps a GQR it sets in a local named for it, such as `gqr1`, and
  uses `sl_ps_load` and its relatives for `qr0`.
- `SL_EA(r, d)`: the address `d(r)` of a load or a store, as a `float*`. Animal Crossing's `vec.c` defines it for
  itself as `PS_EA`.
- `sl_int_rotlw(x, n)` and `sl_int_rlwinm(x, sh, mb, me)`: the rotate and the rotate-and-mask, with the mask's
  bits numbered as the assembly numbers them.

`porting-model.md`'s section on inline assembly names them.

### `sonar::legacy`

`-Wno-changes-meaning` for C++ on GCC. A union whose members are named like the types it holds is ill-formed with
no diagnostic required. CodeWarrior and Clang take it, and the decompilation writes the SDK's `PPCWGPipe` so.

### The override locator

`slport/locate.py` takes a CodeWarrior `asm` function whole: its extent reaches back over `asm` and any `static`
or `inline` before it. libclang's extent starts at the return type, so an override of such a function left `asm`
in the unit. Under `#ifdef __MWERKS__`, the locator sees the host's side, as it sees everything, so an override of
a function with C under `#else` replaces that C.

### `sl_port.py census`

The census these steps report, for any port. It builds the port's game library from a build directory, going on
past failures, and reads the log and the objects. It prints the units that compile and fail, each failing unit's
error count, and each name the objects use that nothing defines: not the game's objects, the port's other
libraries, sonarlib's, or the host's C and C++ libraries. Each name comes with its count of uses. `--json` writes
them. Sorting the errors and names by kind stays the step documents' work, as the kinds are the game's.

## Project OSP

- **The fallbacks:** an override of the portability kind for each function that stays assembly, made by
  `./osp new <address> portability`. It is included in place of the function's definition through the overlay,
  in `override/`, `.cpp` or `.c` as its unit is. Each follows the contract's rule for a fallback and Animal
  Crossing's `vec.c`:
  - one C line or a few for each instruction, in the assembly's order, onto `legacy_fp.h` and `legacy_math.h`;
  - the registers kept as locals of their names: `r` registers as pointers where they hold addresses and as
    `uint32_t` or `int32_t` where they hold integers, `f` registers as `double` or `sl_ps`, and `ctr`, `cr0` and
    `xer_ca` as locals;
  - branches as labels and `goto`;
  - the saves and restores of the registers the function keeps dropped. Stack slots the function uses for its
    data become a local array.
  - a structure that holds pointers, such as a chunk job or `current_matrix`'s owner, read by its fields' names;
    data of floats and integers alone read at the assembly's offsets, which are a host's too;
  - the game's globals read by name, `sin_cos_table`, `current_matrix` and MusyX's constants among them.
- **The entries and the two-register return** as static functions in the first override of their unit by address,
  which the overlay includes before the others:
  - `reorder_matrix_ps_entry` in `reorder_current_matrix_ps`'s override, called by `push_reordered_matrix_ps`'s;
  - `identity_matrix_ps_entry` in `TObjPlayer__sub_803E1F60`'s, called by `push_identity_matrix_ps`'s;
  - and `TObjPlayer__sub_803E1CA4`'s sine and cosine as a static function that returns both, beside the function
    itself, called by `rotate_current_matrix_x_ps`'s.
- **MusyX's four fallbacks** in the port, as the others are, not in sonarlib: a transliteration of the console's
  library is the console's code, which sonarlib does not hold. Step 12's kit drives MusyX on the host; until then
  they are compiled and tested, not called.
- **`LaunchDol`** is an unsupported boundary: starting another program from the disc has no meaning in the port.
  Its override calls `OSPanic` with a message that says so, which the glue logs before it stops the program. Its
  one caller is the trial edition's modem check in `TAdTrialModemChkGC`.
- **`architecture.md`:** its rule "Only the seams call sonarlib" gains the overrides' fallbacks, which include
  `sonar/legacy_fp.h` and `sonar/legacy_math.h`. Those headers are the console's instructions, as the three forced
  headers are its compiler and math library, and no call reaches a system of sonarlib's.
- **The pins** moved: `decomp/` to `osp` at the step's end, and sonarlib to the step's sonarlib commit.

As built (Project OSP a7418e7, its pin at a7bfb4daf and sonarlib at d15e4c5):

- **33 overrides** in `override/`: the 32 functions, and `draw_chunk_vertices_cached`'s missing return.
  - That override returns 0 where the console returns whatever `r3` held, which no caller reads.
  - `pad_03` needs none, as above.
- **`osp_asm` compiles the 13 units again**, as `osp_asm_units`.
  - Each function and datum is in a section of its own, which `osp_game` cannot give without building all of it.
    So `--gc-sections` drops whatever calls a name that nothing defines yet.
  - `tests/asm/data.cpp` stands in for `current_matrix` and `sin_cos_table`, whose units don't link yet.
- **`LaunchDol`'s override declares `OSPanic`** as `dolphin/os.h` does. Its unit can't include that header,
  because it declares `OSResetSystem` otherwise.
- **The console's behavior kept**, each case noted in its override or its test:
  - `fctiw`'s high word, in sonarlib: 0xFFF80000, or 0xFFF80001 for a negative zero, as Dolphin's hardware tests
    found;
  - both chunk transforms are pipelined: they read the record after the last, and a count of 0 puts 0xFFFFFFFF in
    `ctr`;
  - GQR1's scale of 8 for the colors: 1.0 stores as 255, and 255 loads as 255/256. `TCameraCtrl_803D6538.h` calls
    them floats of 0 to 255, which is wrong;
  - `do_src1` and `do_src2` pick the `rsmpTab12khz` entry from `posLo`'s top 3 bits and low 4, not its top 7;
  - `HandleReverb` stores the predelay's position into the predelay buffer, not to `preDelayCurrent[k]`, so the
    predelay is one sample long.

## Tests

sonarlib, in the `unit` tier:

- `base_legacy_fp`:
  - `fctiw` and `fctiwz` at each saturation edge, at a NaN, at ±0 and at halves, and the register's high word;
  - `stfiwx`;
  - `sl_fp_from_words` against MusyX's constant, 2^52 + 2^31;
  - the double fused forms against `fma` and at NaNs;
  - `psq_l` and `psq_st` with each GQR type, `w` 0 and 1, scales 0, 8 and -8, and the clamps at each type's
    range;
  - `rlwinm` with wrapping masks.
- `base_legacy_compiler`: a C++ union whose members are named `u8` to `f32` builds under `sonar::legacy`.
- `tools_port`: the locator's extent over `asm`, `static asm` and `inline asm` functions in a fixture, an
  override of each applied by the overlay, and `sl_port.py census` on the fixture port, one unit failing and one
  name missing.

Project OSP:

- `osp_asm`: a test that links the 13 units' objects from `osp_game` with unused sections dropped and calls each
  fallback on fixed inputs:
  - exactly where the result is exact: the matrix stack's pushes and identities, copies, table reads and integer
    results;
  - otherwise against values worked from the assembly by hand, to the last place the console's order allows;
  - MusyX's four on an impulse and a constant signal, with their samples clamped at the edges;
  - the color converters at 0, 255 and halfway.

  `LaunchDol` is not called. Bit for bit against the console is step 17's.
- The census by `sl_port.py census`: the 13 units compile.

## Proof

- pso-decomp, built clean at the step's end:
  - the DOL the same bytes;
  - every object the same but for the rename and the fold's two units, by `zkit objects --compare`;
  - `zkit progress --since session --check` loses nothing;
  - `zkit quality --since 59ec9b76c` raises no category;
  - `zkit hygiene` clean;
  - upstream's `tools/check_pr.py` passes against 59ec9b76c.
- Reported in the developer's table, for 59ec9b76c and the step's end: matched data, exact functions, linked units,
  total units and quality debt, with the drops by category.
- sonarlib's `dev` preset passes, with the tests above.
- In Project OSP, `./osp update` moves the pin with its gate passing, and `./osp test` passes with `osp_asm`.
- Reported by `sl_port.py census`: the units of `osp_game` that compile, against 1,847, and the names missing at
  link, against 4,175. The 13 units are expected to compile, and three of the union's six,
  `TObjLight_803DF220`, `TObjPlayer_803E2810` and `text_803E2D70`. `TObjFish` and `TObjPlayer_803E21B8` keep a
  declaration, a return and a cast for 7b and 7c: 1,863 in all.

Done 2026-11-21. pso-decomp, built clean at a7bfb4daf:
- the DOL is the same bytes;
- `zkit objects --compare` finds all 2,448 objects identical to 59ec9b76c's, once the two renames are given;
- `zkit progress --check` finds no counter changed, and the two functions renamed at their addresses;
- `check_pr.py` passes against 59ec9b76c, with no regressions and all 2,448 units linked exact;
- `zkit hygiene` finds the step's commits clean. Its problems are all upstream's, in the commits from 59ec9b76c back
  made under the GitHub identity, and in `symbols.txt`'s size.

| | 59ec9b76c | a7bfb4daf |
|---|---|---|
| Matched data | 100.00% (1,758,510 bytes) | 100.00% (+0) |
| Exact functions | 27,572 | 27,572 (+0, no regressions) |
| Linked units | 2,448 | 2,448 (+0, all exact) |
| Total units | 2,448 | 2,448 (+0, no fold) |
| Quality debt | 260,542 | 260,532 (-10, no category up) |

Two categories dropped: hand-mangled member names by 7, from `draw_chunk_vertices_cached`, and `argN` parameters by
3. The others are unchanged.

sonarlib's `dev` preset passes, 105 of 105, at d15e4c5.

In Project OSP:
- `./osp update` moved the pin to a7bfb4daf's tree with its gate passing, and `./osp check` passes;
- `./osp test` passes all 9 tests, `osp_asm` among them;
- `sl_port.py census` finds 1,863 of `osp_game`'s 2,276 units compiling, against 1,847, and 4,114 names missing at
  link, against 4,175;
- the 13 units compile, and so do `TObjLight_803DF220`, `TObjPlayer_803E2810` and `text_803E2D70`;
- `TObjFish` and `TObjPlayer_803E21B8` fail as planned, for 7b and 7c.

## What it leaves out

- **Bit for bit against the console** (step 17): the fallbacks compute the console's arithmetic, and step 17's
  goldens and replays check it.
- **The GX FIFO writes** in `text_803E2F28.cpp` and the union's units, through `GXWGFifo`, which step 11 moves to
  seams.
- **MusyX on the host** (step 12).
- **Starting another program**, which stays unsupported.
- **The other units' errors** (7b and 7c) and **the link** (7d and 7e).
- **Names from evidence** for the placeholders, `TObjPlayer__sub_803E1CA4` among them.
- **`current_matrix` declared once** in its owner's header (7b), and made a pointer (7c), with
  `GinjaTextureMatrices.h`'s prototypes made the SDK's.
- **`TCameraCtrl_803D6538.h`'s comment** on the colors' scale, which GQR1 contradicts.
- **What's left upstream in the units:**
  - the weighted transform's C under `#else` in `text_803E2F28.cpp`, which was never proved and which its override
    replaces. That leaves its static helper `transform_chunk_vertex` unused on a host, with `WeightedChunkVertex`
    beside it;
  - the two warnings on `lbl_805D46E8` and `lbl_805D46F8`, defined `extern "C"` with an initializer.
- **MusyX's layouts on a host** (step 12):
  - `ReverbHICallback` reads `S_803BF408::f1A8`, the console's offset 0x1A8, which is not the host's `crossTalk`;
  - `sndAuxCallbackChorus` passes `do_src1` and `do_src2` `&c->src`, a `Src_803BF884`, which has no `trigger` or
    `target`. The fallbacks read those as `ChorusSrcInfo_803BFBF0`'s, at 0x1C and 0x20, which on a host lie past the
    structure.

## Documents

- [roadmap.md](../roadmap.md): step 7's row as 7a to 7e, the status line.
- [steps/README.md](README.md): the group's and 7a's rows.
- [porting-model.md](../porting-model.md): the new instructions in Inline assembly and paired singles (when built).
- Project OSP's `docs/architecture.md`: the fallbacks' exception to "Only the seams call sonarlib" (when built).
