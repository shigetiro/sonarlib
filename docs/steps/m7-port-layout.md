# The port layout: a repository of its own

M7's first steps move ports out of the decompilations' repositories. A port becomes a repository of its own, with the decompilation and sonarlib as submodules pinned to one commit each, and every edit to the game's code in the port's own files ([decisions.md](../decisions.md) D15, D48, D49). Steps 1a to 1c build the tools and start two ports on them, Twilight Princess's and Phantasy Star Online's. Steps 1d and 1e, specified later, share the Dolphin SDK's glue from sonarlib and move Animal Crossing's port onto the layout.

## Why

Animal Crossing's port is a branch of the decompilation with a `port/` directory. On 2026-11-17 the branch edited 437 of the decompilation's files outside `port/`, 104 headers and 333 sources, in 1,138 hunks: 238 of the files by 4 lines or fewer, 140 by 5 to 20, 59 by more. Each upstream change near one of them is a merge into the port's branch by hand.

The developer asked for the decompilation as a submodule, with every edit in files of the port's own, kept up as the decompilation goes on: pulled from upstream as it is, folding and renames included, with nothing regressing. Twilight Princess's decompilation (`zeldaret/tp`) is 2,583 of 2,608 units matched; Phantasy Star Online's (`pso-decomp`), the developer's own, is 2,557 of 3,096, and 528 of its units have no source yet. Both are still changing.

## What changes

- **The repository.** A port is `<port>/decomp` (the decompilation), `<port>/sonarlib`, and the port's files beside them ([porting-model.md](../porting-model.md), Where a port lives). The matching build is the submodule's own and is never touched.
- **Three sizes of edit.** A unit the port replaces whole, as the SDK's units are; a function it overrides, one a file, keyed by its original's module and address; a header it shadows at the same include path. 1,138 hunks in 437 copied files become overrides of the functions they touch, and the edits that keep the match go upstream.
- **A lock and a gate.** `port.lock` records the pin and each override's and shadowed header's base. Each configure checks it against the tree. The pin moves only through `sl_port.py update`, which finds each overridden function again by its address, merges upstream's change to it three ways, and keeps the new pin only when the port's gate passes.

## Why an address

A matching decompilation builds the same executable at every commit, so the address of a function in the original never changes. Everything else about it can: its file is renamed or split, a placeholder name such as `fn_8004AA04` gets its real one, an assembly unit is decompiled and joins the build. Phantasy Star Online's units are named by address where nothing better is known yet (`pso/unk/text_8004AA04.cpp`), and folding renames them. An override keyed by a path or a name would break at each of those; one keyed by its address is found again through the decompilation's own tables:

1. the module's `symbols.txt` gives the symbol at the address;
2. its `splits.txt` gives the unit whose `.text` holds it;
3. `objdiff.json` gives the unit's source;
4. clang, through its Python bindings, gives the definition's extent in that source, matched by the symbol's class, name, parameter count and parameters' types.

Only steps 1 to 4 need clang, and only `lock` and `update` take them. A configure reads the lock and checks blob hashes.

## 64-bit

A port builds one way: 64-bit, little-endian (D35). A GameCube game's big-endian data is converted at import or swapped where a seam reads it ([porting-model.md](../porting-model.md), 64-bit and endianness), and its 32-bit pointer fields are widened by declared Portability edits, which are overrides and shadowed headers like any other. No patch set holds the 64-bit edits apart, since a patch breaks at any change near its context and records no owner or kind. A 32-bit x86 build of the same files stays possible for bring-up. A Switch game is 64-bit and little-endian already.

## The renderer is not Animal Crossing's

The shaders and the material lowering are GameCube-generic: they compile GX's TEV and lighting from a classic material's record, whatever kit made it (D47). Animal Crossing is named in core only in comments. What is still Animal Crossing's is the Dolphin SDK glue in its port's `adapter/` directory: about 2,000 lines in nine files that define the SDK's OS, DVD, card, pad, video, audio, DSP, ARAM and GBA functions over sonarlib's kits, of which about 25 lines name the game. Step 1d moves it into sonarlib for every GameCube port. The new kits Twilight Princess and Phantasy Star Online need are middleware kits: J3D, JPA and JAudio2 for Twilight Princess (M7's work); Ninja and Ginja's models, MusyX's sound and CRI's ADX streams for Phantasy Star Online.

## Steps

| Step | Work | Spec |
|---|---|---|
| 1a | The port layout's tools: `tools/port/sl_port.py` and `cmake/SonarPort.cmake` | [m7-1a.md](m7-1a.md) |
| 1b | Twilight Princess's repository on the layout | [m7-1b.md](m7-1b.md) |
| 1c | Phantasy Star Online's repository on the layout | [m7-1c.md](m7-1c.md) |
| 1d | The Dolphin SDK's glue in sonarlib, Animal Crossing's port defining none of it | specified later |
| 1e | Animal Crossing's port in a repository of its own, every test and golden unchanged | specified later |
