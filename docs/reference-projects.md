# Reference projects

## Target decompilations

The counts below were measured on each decompilation's main branch and drift as those projects change. They are given to size seams, not as exact figures. Call counts exclude the SDK's own sources.

### Twilight Princess ([zeldaret/tp](https://github.com/zeldaret/tp))

| Area | Finding |
|---|---|
| State | GameCube version fully matching |
| Middleware | JSystem: J3D, J2D, JPA, JUT, JKR, JAudio2 |
| GX in middleware | About 1,450 calls in JSystem |
| GX in game code | About 3,100 calls in `d_*` and `m_Do_*`, about 2,770 of them outside debug blocks, and 443 in 14 of 767 actors. 129 distinct GX functions, 184 counting JSystem's. Heaviest files: `d_kankyo_rain` (680), `d_drawlist` (447), `m_Do_graphic` (425), `m_Do_ext` (331). |
| Hardware tricks | 16 texture-copy sites. Depth copied as Z16 and read back as IA8. Logic-op OR for shadow packing. `GXPeekZ` in `d_drawlist` affects gameplay. |
| Other seams | `JUTGamePad` (10 pad calls), `m_Do_MemCard` (64 memory-card calls), about 70 disc calls, `JUTVideo` and `JFWDisplay` |
| Audio | JAudio2 on custom DSP microcode. Seam: `JASDsp::TChannel` and about 34 functions. AX is not linked. |
| Loop | `main01` in `m_Do_main.cpp`. Process management runs peek-Z, painter (drawing the previous tick's lists), create and delete, execute, then draw. Gameplay at 30 Hz. |
| Assets | BMD and BDL models with raw display lists; BDL's `MDL3` block holds precompiled register display lists. Loading goes through `dRes_info_c::loadResource` and `J3DModelLoader`. |
| Hazards | About 80 inline assembly blocks without a C fallback (`JMath`, `J3DTransform`, the movie player). 295 `JSUConvertOffsetToPtr` sites. `u32` pointer fields in stage and collision data. Resource and stage data parsed in place: 23 file types in `dRes_info_c::loadResource`, and about 34 stage chunk types. |
| Existing PC port | Dusklight, described below |

### Dusklight, the existing Twilight Princess port

Dusklight ([TwilitRealm/dusklight](https://github.com/TwilitRealm/dusklight)) is the largest port built on aurora, and the closest comparison for sonarlib.

| Area | Finding |
|---|---|
| Base | aurora (WebGPU through Dawn) and borealis, an application framework. 64-bit builds for Windows, Linux, macOS, iOS, tvOS and Android. |
| Size | About 75,600 lines of port code in its own directory. Decompilation files are edited in place, about 1,660 in all: `TARGET_PC` blocks in 497 of them, and `DUSK_*` macros in about 1,500. |
| Time | Fixed 30 Hz simulation with one tick of presentation latency. Catch-up runs at most 64 ticks per presented frame (4 times its 16× maximum time scale). A gap over 250 ms skips the backlog and resets history. |
| Interpolation | Draw lists are recorded once per tick. On presented frames between ticks, the painter runs again and re-emits GX calls, with J3D matrices substituted from a map keyed by address. Seven processes set a flag (`draw_interp_frame`) and still run their draw code every presented frame: environment, stage background, HUD, menus, game over, title and name entry. |
| Per-system work | Separate interpolation handlers for the camera, JPA particles, material animation, CPU-deformed vertices, 3D lines, 2D and menus, and per-owner sample histories for chains, the hookshot, rain and the map. 108 files reference them. |
| Cuts | No distance-based teleport detection. Cuts are flagged by hand at 40 sites in 11 files, mostly camera and event code. |
| Endianness and pointers | Swap-on-read fields: about 950 in 83 headers. Resource pointer fields stay 32-bit: about 50 self-relative `OffsetPtr` fields relocated in place, and about 190 base-relative offsets in JSystem animation data, resolved at load. Bulk arrays are swapped at load. |
| Readbacks | `GXPeekZ` calls are unchanged. aurora answers them from an asynchronous depth snapshot, a frame or more late. aurora's main branch replaces `GXPeekZ` with `AuroraReadback*` functions. |
| Audio | JAudio2 is kept, with edits in 22 files. The DSP is replaced by a custom high-level renderer (about 950 lines), with Freeverb for reverb. |
| Enhancements | Render scale, widescreen, bloom, depth of field, shadow resolution, texture replacement, HUD scale; ambient occlusion and dynamic shadows as mods |

### Melee ([doldecomp/melee](https://github.com/doldecomp/melee))

| Area | Finding |
|---|---|
| State | Fully matching, 1,137 objects |
| Middleware | HSD (sysdolphin) |
| GX | 1,352 calls outside the SDK: HSD 686 (all in 18 files), `lb` 387, `mp` 198. About 300 are collision debug drawing. `pobj.c` calls display lists and skins envelopes on the CPU. |
| Assets | `.dat` archives relocated in place in `baselib/archive.c`. `tools/dat-cli` (Rust, AGPL) generates native readers from DWARF and `DAT_*` macros. |
| Existing native build | A `TARGET_PC` preset builds 32-bit x86 against aurora, excluding 13 files |
| Audio | AX in `synth.c` (44 calls) and `axdriver.c` (13 calls) |
| Loop | The scene loop (`gm_801A4D34` in `gmscene.c`) runs fixed 60 Hz ticks with catch-up, driven by the pad alarm, then renders once |
| Existing PC port | melee-pc, on aurora. High-refresh interpolation is planned there, not done. |

### Animal Crossing ([Prakxo/ac-decomp](https://github.com/Prakxo/ac-decomp))

| Area | Finding |
|---|---|
| State | Fully matching, about 4,100 objects |
| Engine | Zelda64-engine lineage. Game code builds N64 display lists (`Gfx`) with the `OPEN_DISP` family of macros: about 1,600 uses of `OPEN_DISP` and `CLOSE_DISP`, and 4,331 of all the `*_DISP` macros. It uses a matrix stack (`sys_matrix.c`). |
| Rendering seam | emu64 (`emu64.c`, 5,586 lines) interprets F3DEX2 display lists into GX. GameCube extensions embed raw GX display lists (`G_DL_GXDL`). |
| GX outside emu64 | 6 calls in game code (`copy_efb_to_texture` in `m_play.c`), 212 in JSystem 2D, 538 in the NES emulator |
| Tick rate | One tick per retrace (60 Hz on NTSC). `SetGameFrame(n)` passes n vertical blanks per tick to `JFWDisplay::setFrameRate`. Every game state sets 1 (`game_ct`, menus, wipes). The only call that sets 3, in `m_play.c`, ends a frame-buffer transition that needs `fb_mode` to be `FBDEMO_MODE_CREATE`, and nothing sets it, so it never runs. A frame that overruns a retrace waits for the next one and the game slows down; it never catches up. |
| Audio | `jaudio_NES`, an early JAudio: sequenced voices on DSP channels with custom microcode (`dspinterface.c`), plus CPU mixes from an RSP simulation (`rspsim.c`) and the NES emulator's sound (`emusound.c`) |
| Hazards | `Gfx` words hold 32-bit pointers. The NES emulator core has about 4,430 lines of assembly. |
| Existing PC port | ACGC-PC-Port: a custom GX-to-OpenGL 3.3 layer, 32-bit |

### Phantasy Star Online (pso-decomp)

Incomplete; not a target yet. It makes 627 GX calls across 53 game files, drawn directly from game code and Ninja/Ginja middleware. Other SDK use:

| API | Calls |
|---|---|
| OS | 285 |
| CARD | 104 |
| VI | 87 |
| PSMTX | 78 |
| DVD | 62 |
| AR | 16 |
| PAD | 16 |
| ARQ | 14 |
| AI | 11 |
| DSP | 8 |

Audio is MusyX (about 14,000 lines) over a hardware layer of about 40 functions. pso-rewritten is a separate rewrite with its own renderer.

### Xenoblade Chronicles 2 (xb2chron)

| Area | Finding |
|---|---|
| State | About a third matched |
| Platform layer | `ml::Dev*` abstract devices with Switch implementations: `DevGraph`, `DevPad`, `DevFileTh`, `DevClock` |
| GPU | NVN in 4 grlib and `ml` files: 149 call sites over 76 entry points |
| Shaders | `.wishp` containers of compiled Maxwell code with reflection data. No source. |
| Loop | `WorkRoot::run`: 30 Hz, a render thread, snapshots swapped between banks |
| Hazards | Fibers. SDK object sizes built into game structures. `long` assumed 64-bit. |

### Other Switch decompilations

- **Breath of the Wild** ([zeldaret/botw](https://github.com/zeldaret/botw)): rendering and audio libraries are a few percent done, and Havok and NEX are binary-only. Not viable as a target.
- **sead** ([open-ead/sead](https://github.com/open-ead/sead)): platform code sits in per-platform directories: graphics, file devices, threads, heaps, primitives and controllers, plus the game framework's `nx/` directory. A PC platform built on sonarlib is plausible.

## Prior art

sonarlib is GPL-3.0-or-later ([decisions.md](decisions.md) D18). Code may be adapted from permissive and GPL-compatible sources, keeping their notices. Sources with no license, or noncommercial terms, contribute ideas only.

| Project | What it is | License | What sonarlib takes |
|---|---|---|---|
| [aurora](https://github.com/encounter/aurora) | GameCube and Wii SDK compatibility layer on WebGPU (Dawn) | MIT | Texture decoders, TEV-to-shader key design, vertex pulling, framebuffer copy format conversion, pipeline cache warmed from an initial database, which sonarlib builds on the player's machine, logical viewport mapping |
| [Dusklight](https://github.com/TwilitRealm/dusklight) | Twilight Princess port on aurora and borealis | CC0 | Fixed tick with one tick of presentation latency; its list of camera-cut sites; history reset after a long gap; J3D capture points; the per-system interpolation cases, as a checklist for `kits/jsys` |
| [libultraship](https://github.com/Kenix3/libultraship) | N64 display-list runtime used by Ship of Harkinian | MIT | Replaying a retained frame per presented frame; the last subframe is exact; `Gfx` widening |
| [Ship of Harkinian](https://github.com/HarbourMasters/Shipwright) | Ocarina of Time port; matrix-operation recording for interpolation | No license detected | Ideas only: label and ordinal matching, blending in actor space, angle-jump snapping |
| [RT64](https://github.com/rt64/rt64) | N64 renderer with high-frame-rate interpolation | MIT | Matrix groups with IDs and per-component modes, HUD alignment flags, velocity in vertices |
| [Zelda64Recomp](https://github.com/Zelda64Recomp/Zelda64Recomp) | Majora's Mask recompilation with tagging patches | GPL-3.0 | ID ranges per subsystem; culling patched for widescreen, which sonarlib splits into a game result and a drawing result ([decisions.md](decisions.md) D40) |
| Sonic Adventure 2 Battle Recompiled | GameCube static recompilation on aurora | PolyForm Noncommercial | Ideas only: tagging by drawing task and ordinal, camera-cut detection |
| [sms-pc-port](https://github.com/chasem-dev/sms-pc-port) | Super Mario Sunshine port | MIT | Higher simulation rate through the game's own movement subticks; an audit of animation timing |
| [ACGC-PC-Port](https://github.com/flyngmt/ACGC-PC-Port), Open-Nectar (Pikmin) | Ports with custom GX-to-OpenGL layers | Not checked | Reference only |
| [Dolphin](https://github.com/dolphin-emu/dolphin) | GameCube and Wii emulator | GPL-2.0-or-later | The `.dff` reader; the integer math its pixel shader generator writes, which core's material shaders reproduce; its ubershaders and hybrid compilation, the model of the general shader and its specialization until M6 step 16x deletes them ([decisions.md](decisions.md) D47); framebuffer copy handling; custom-mip detection; the Gekko floating-point helpers (reciprocal estimate tables, rounding of single-precision multiplies); and the memory card and GCI code, with its reading of GCS and SAV save files (`formats/card`); its own card code, linked from a build of its tag 2609, checks sonarlib's card images and save files in the Dolphin tier ([validation.md](validation.md)) |
| [FifoCI](https://github.com/dolphin-emu/fifoci) | Dolphin's GPU regression testing | BSD-2-Clause | The oracle pattern |
| Switch static recompilations | NVN on Vulkan, Maxwell shaders translated offline with the Ryujinx translator | Various | The shader translation approach, kept in an offline tool ([decisions.md](decisions.md) R9) |
| pso-rewritten | The maintainer's PSO rewrite | GPL-3.0, maintainer's own | See below |
| [SDL3](https://github.com/libsdl-org/SDL) and [SDL_shadercross](https://github.com/libsdl-org/SDL_shadercross) | Platform, GPU and audio; shader cross-compilation | zlib | Backend and toolchain |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | SPIR-V to GLSL, ESSL and MSL | Apache-2.0 | Toolchain |
| FSR 1, CAS, NVIDIA Image Scaling, SMAA, Snapdragon GSR | Spatial upscalers, sharpening, anti-aliasing | MIT, BSD | Post-processing chain |

## Mods and saves in other projects

[platform.md](platform.md) designs sonarlib's mods and saves ([decisions.md](decisions.md) D36, D37) from these projects. They are different kinds of program, and the kind decides what a mod can target:

- **Source ports** compile a decompilation for the host. Functions and data get host addresses that change with every build, compiler and platform, and data is in native layout. Names and declared events are the only stable handles. sonarlib ports are this kind.
- **Static recompilations** translate the console binary into host code. Functions keep their console addresses and data stays in emulated console memory, so mods and cheats can target console addresses: the console binary never changes, however the host program is built.
- **Official PC releases** ship one binary, so mods can patch its fixed addresses.
- **Emulators** run the console binary itself.

| Project | Kind | Mods | Saves and online play |
|---|---|---|---|
| Dusklight | Source port | `.dusk` zip with `mod.json`: disc file overlays, texture packs, Luau scripts and native C++ libraries. Versioned C service tables. Pre, post and replace hooks on game functions by name; a second replace on one function is a conflict unless the mod sets a policy. | GCI files. A `.dusksave` zip carries the GCI plus mod data; mods store blobs per save slot. |
| Ship of Harkinian, 2 Ship 2 Harkinian | Source ports | Asset archives in `mods/`, later ones overriding earlier, gated by game version. Code mods are forks: GameInteractor hooks are compiled in, and `REGISTER_VB_SHOULD` lets code veto one original behavior. | JSON with a version per section, written to a temporary file and swapped in. Converters import N64 saves; 2 Ship 2 Harkinian accepts them by drag and drop. |
| libultraship scripting | Runtime for source ports | C in the asset archive, compiled at load by TCC or shipped prebuilt per platform. Engine and game version gates, dependencies sorted with cycles rejected, hashes and Ed25519 signatures with a trust level, events with priority and cancellation. | Left to each port |
| Zelda64Recomp | Static recompilation | Mods are C compiled to console code against the game's symbols, and the patched console code is recompiled when mods load. Many hooks per function; two replacements of one function make the mods incompatible. Mods export functions and declare events for each other. A zip with a manifest of dependencies and version gates. The macOS build is signed with library validation off so mods can load. | The console's flash image as raw bytes, written by a background thread with a backup |
| Unleashed Recompiled | Static recompilation | Asset mods compatible with Hedge Mod Manager. No code mods: it does not recompile patched console code at load, and self-built host binaries differ, so popular code patches are built in as options. | The game's own save data unchanged; port data in separate files, each with a magic and a version |
| sm64coopdx | Source port | Lua scripts and model packs; no native code | Online play: the host sends its version and its mod list with a hash per file, and clients download what they lack |
| SADX Mod Loader | Official PC release | A DLL per mod, with a versioned helper table. Hooks are jumps written at fixed addresses of the one shipped binary, one per function. Windows x86 only; noncommercial license, ideas only. | The game's own files |
| Dolphin | Emulator | Graphics mods: JSON that targets draws, copies and textures and skips, moves or reshades them. Gecko and Action Replay codes patch console addresses; online play syncs which are enabled. Riivolution patches the disc at load. | GCI folders and card images. The importer rebinds saves tied to a card's serial (Phantasy Star Online). Wii saves are plain files in the emulated internal storage; the console's export file is encrypted and signed with console keys. |

What sonarlib takes:

- **Hook by name and check the build.** A source port has no fixed binary, so the address-based patching that works for recompilations, official PC releases and emulators does not apply. Names are stable; a native mod still targets one build.
- **Many observers, one replacement.** Pre and post hooks stack; a second replacement is refused at load and names both mods. Events that ask a question, like `REGISTER_VB_SHOULD`, remove most reasons to replace a function.
- **A library mod system.** Compiled-in hooks make every code mod a fork of the port. A loaded mod with services and hooks does not.
- **Online play compares mod sets by hash** before a session starts.
- **Keep the game's save bytes as the console wrote them.** Port and mod data go in their own versioned sections, so every original format is an adapter at import and export. JSON for the game's own data means a migration for every field change.
- **Card code is reusable.** Dolphin's memory card and GCI code is GPL-2.0-or-later, so `formats/card` can adapt it with its notices.

## Lessons from pso-rewritten

pso-rewritten showed that decoupled time, high-frame-rate presentation and modern effects work on GameCube content. It also showed what to do differently in a library:

- **Blend on the GPU.** It blended vertices on the CPU and uploaded them every presented frame. sonarlib uploads both ticks once and blends in the vertex shader.
- **Do not copy whole game state every tick.** Presentation state should be the recorded frame, not a snapshot of game fields.
- **Clamp catch-up.** Its clock had no catch-up limit.
- **Keep more than one backend and shader target from the start.** Code written for one backend and one shader format resists a second.
- **Keep the renderer game-agnostic.** Its renderer was shaped by Ginja's material fields. sonarlib's materials are shaped by the hardware's capabilities, and middleware meaning lives in kits.
- **Derive surface tags, do not place them.** Tagging surfaces for dynamic lighting, shadows and reflections worked, but every tag was placed by hand. sonarlib derives draw classes from the hardware model, kits, analysis and rule files ([decisions.md](decisions.md) D30).
- **Make visual ranges a setting.** It replaced the game's short visual ranges (ground marks, indicators, lens flares, sunbeams and ambient particles) with the camera's far plane at every graphics preset, in each effect's own code, and kept their gameplay ranges. Distant ambient particles come from cosmetic emitters with a random stream of their own. sonarlib makes distance fades and pop-in one setting, with hooks in ports and kits ([rendering.md](rendering.md), Distance and detail).
- **Make bindings and audio configurable.** Fixed input bindings and a game-shaped audio API become per-kit configuration.
- **Keep documentation describing how things are.** Progress journals drift from the code.

Parts to bring over, adapted to the library's API:

- the rational fixed-rate clock;
- input partitioning by tick deadline;
- the frame pacer;
- frame telemetry;
- the worker pool;
- the settings transaction;
- package staging with provenance;
- the Dolphin capture scripts;
- tier-labeled test registration;
- the zero-allocation presentation test;
- the frame-rate sweep tests.
