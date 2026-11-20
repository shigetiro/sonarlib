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

## What it leaves out

- **The SDK's glue** (step 6), with the constants cast to the console's hardware addresses.
- **The structures read at raw offsets**, typed tables and `new` sized in the console's bytes (step 8). A raw offset
  that a call's cleanup reaches is cleaned with it.
- Names: a function keeps its placeholder name, and the source's own mangled definitions stay.

## Documents

- [roadmap.md](../roadmap.md): step 5's row, the status line.
- [steps/README.md](README.md): step 5's row.
