# M6 steps 6b to 6n: from packages to the first goldens

An overview of a group of M6's steps. Their rows are in the table of steps in [roadmap.md](../roadmap.md#steps), and each step's spec is a file of its own beside this one.

Step 6 was one row, "port glue and a runnable program", until 6a took the kit's entry points. The rest is thirteen steps, in this order, each specified in a document change of its own before it starts. The port's `port` branch at 8404023e links no executable yet and has no DVD, VI, PAD or GX symbols; its `port-old` branch had them through adapters on the disc image and the GX front end, and is a record of what the port needs, never a source. Disc data reaches the game through the importer's packages from the first frame on, with no converters at load as an interim. The SDK's own GX units serve only the files `seam-policy.toml` lists and the differential test; emu64 in the program is the kit. VI and PAD are kits of their own, for any GameCube port ([decisions.md](../decisions.md) D44).

The program's step, once one row, is four. Linking the game showed 144 undefined symbols (DVD 17, VI 12, PAD 10, GX 97, and 8 others) and 13 of the SDK's 21 GX units not compiling on the host. Booting showed that deterministic time stops while the tick thread sleeps, which boot does for 2.5 seconds (`boot.c:262`). So time comes first, then the program running to play's first frame with emu64's entry points doing nothing, then the kit behind them, then the seam.

**6b: packages,** specified in full in [Step 6b](m6-6b.md).

**6c: Animal Crossing's importer, for Town's first frame,** specified in full in [Step 6c](m6-6c.md).

**6d: `kits/vi` and `kits/pad`,** specified in full in [Step 6d](m6-6d.md).

**6e: time while every game thread waits,** specified in full in [Step 6e](m6-6e.md).

**6f: the port's program, to play's first frame,** specified in full in [Step 6f](m6-6f.md).

**6g: emu64 on the kit,** specified in full in [Step 6g](m6-6g.md).

**6h: the GX seam,** specified in full in [Step 6h](m6-6h.md).

**6i: frame captures,** specified in full in [Step 6i](m6-6i.md). The differential test was one step; its comparison, which is core's and any port's, comes first.

**6j: the emu64 differential test,** specified in full in [Step 6j](m6-6j.md).

**6k: a window,** specified in full in [Step 6k](m6-6k.md). Goldens need the presenter on the main thread and the game off it, and a player needs to see the game, so the window comes first.

**6l: the game's sound,** specified in full in [Step 6l](m6-6l.md). Step 6k's first window run with sound crashed in the game's own sound engine within seconds of boot: jaudio_NES's sequence player read a command no sequence holds (`MK_load` with table type 209, then `__Link_BankNum` on no table, `track.c` and `system.c`). No run had reached that engine before: headless runs never start sound, and the AI/DSP glue's tests (`ac_ai_dsp_port`, `ac_audio_port`) drive the glue, not the game's sequences. So 6k ships without sound, and this step brings it up.

**6m: the boot jingle,** specified in full in [Step 6m](m6-6m.md). The jingle at the Nintendo logo is not the sequenced engine's: it is JAudio1's (`Jaq_*`, `bankdrv.c`, `waveread.c`), the only use the game makes of the DSP's channels, from a sequence, a bank and a wave set linked into the executable (`game64_dummy.c_inc`), and its samples, `nintendo_hi_0`, linked in too (`BootSound`). Its formats, IBNK and WSYS, are JAudio1's, which other GameCube games share (Pikmin, Luigi's Mansion, Super Mario Sunshine), so their converter is sonarlib's, beside `kits/jaudio`, and the port only calls it. Step 6f's edit keeps the jingle off until then.

**6n: the first port goldens,** specified in full in [Step 6n](m6-6n.md) ([validation.md](../validation.md), Port goldens). Frames from boot, keyed by game events, compared with Dolphin's at 1x with enhancements off.

- **Decided (2026-11-06):** Dolphin is `dolphin-emu-nogui` built from upstream's tag 2609, outside both repositories, run with `-p headless` and PNG frame dumps. The first goldens are no-input boot frames up to play's first frame, with a fixed clock and memory card on both sides and no movie; input replays are a later step. Frames are keyed by game events, not ticks: Dolphin's DVD reads take time and the port's do not, so the same frame falls at different ticks (the port shows the Nintendo logo for 335 frames, Dolphin for about 465). The keys are game variables, read in Dolphin through upstream's MemoryWatcher at addresses from the decomp's symbols, the REL's through the OS module list, and natively in the port; `tools/capture` proves its mapping from dumped PNG to key. The scenes: the boot logo's fade-in frames, a held frame, the first fade-out frames, and play's first frames. The goldens are made by the test: the port's `ctest` runs `tools/capture` with Dolphin and the player's disc and caches the PNGs in the build tree, keyed by Dolphin's version, the disc's SHA-1 and the capture settings, and the test is skipped without Dolphin or the disc. Nothing derived from the game is committed ([porting-model.md](../porting-model.md), Bring your own game).
